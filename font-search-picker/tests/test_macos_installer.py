import contextlib
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = Path(os.environ.get('FONT_PICKER_SCRIPTS', ROOT / 'scripts'))
sys.path.insert(0, str(SCRIPTS))
import install_font_picker_macos as installer
import macho_load

HOST = Path(os.environ.get('FONT_PICKER_TEST_HOST', installer.DEFAULT_APP))
EXTRA_LOAD = '@rpath/OtherPatch.dylib'


@unittest.skipUnless(sys.platform == 'darwin' and (HOST / installer.TARGET_REL).is_file(),
                     'a signed macOS Resolve fixture is required')
class InstallerTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.app = self.root / 'Resolve Fixture.app'
        self.target = self.app / installer.TARGET_REL
        self.target.parent.mkdir(parents=True)
        shutil.copy2(HOST / installer.TARGET_REL, self.target)
        self.original = self.target.read_bytes()
        if self.original != macho_load.remove_load_all_arches(self.original, installer.LOAD_PATH):
            self.skipTest('set FONT_PICKER_TEST_HOST to a host fixture without a picker mount')
        self.payload = self.target.with_name(installer.DYLIB_NAME)
        self.backup = self.target.with_name(installer.BACKUP_DIR)
        config_dir = self.root / 'config'
        config_dir.mkdir()
        self.config = config_dir / 'config.json'
        self.config.write_text('{"enabled":false,"favorites":["Arial"]}\n')
        self.config_before = self.config.read_bytes()
        config = patch.object(installer, 'get_config_dir', return_value=config_dir)
        config.start()
        self.addCleanup(config.stop)
        self.addCleanup(self.assert_config_unchanged)

    def assert_config_unchanged(self):
        self.assertEqual(self.config.read_bytes(), self.config_before)

    def assert_no_transaction_left(self):
        self.assertEqual(list(self.target.parent.glob('.fontpicker-stage-*')), [])

    def test_install_upgrade_uninstall_restores_exact_bytes_and_signature(self):
        self.payload.write_bytes(b'pre-existing unmounted plugin')
        installer.cmd_install(self.app, True)
        first = self.target.read_bytes()
        self.assertTrue(all(installer.LOAD_PATH in s['paths'] for s in macho_load.slices(first).values()))
        installer.cmd_install(self.app, True)
        self.assertEqual(first, self.target.read_bytes())
        installer.cmd_rollback(self.app, True)
        self.assertEqual(self.target.read_bytes(), self.original)
        installer.verify_binary(self.target)
        self.assertFalse(self.payload.exists())
        self.assertFalse(self.backup.exists())
        self.assert_no_transaction_left()

    def test_incompatible_target_never_changes_payload(self):
        self.payload.write_bytes(b'original payload')
        with patch.object(macho_load, 'add_load_all_arches', side_effect=ValueError('insufficient padding')):
            with self.assertRaisesRegex(ValueError, 'insufficient padding'):
                installer.cmd_install(self.app, True)
        self.assertEqual(self.payload.read_bytes(), b'original payload')
        self.assertEqual(self.target.read_bytes(), self.original)
        self.assertFalse(self.backup.exists())
        self.assert_no_transaction_left()

    def test_failure_after_commit_restores_existing_or_absent_payload(self):
        for previous in (None, b'prior dylib'):
            with self.subTest(previous=previous):
                if previous is not None:
                    self.payload.write_bytes(previous)
                original_verify = installer.verify_binary

                def fail_live_payload(path):
                    if path == self.payload:
                        raise subprocess.CalledProcessError(1, ['codesign'], stderr='simulated post-write failure')
                    original_verify(path)

                with patch.object(installer, 'verify_binary', side_effect=fail_live_payload):
                    with self.assertRaises(subprocess.CalledProcessError):
                        installer.cmd_install(self.app, True)
                self.assertEqual(self.target.read_bytes(), self.original)
                if previous is None:
                    self.assertFalse(self.payload.exists())
                else:
                    self.assertEqual(self.payload.read_bytes(), previous)
                self.assertFalse(self.backup.exists())
                self.assert_no_transaction_left()

    def test_uninstall_preserves_a_later_patch(self):
        installer.cmd_install(self.app, True)
        staged = self.root / 'later-patch.dylib'
        updated = macho_load.add_load_all_arches(self.target.read_bytes(), EXTRA_LOAD)
        installer.stage_target(staged, self.target, updated)
        os.replace(staged, self.target)
        previously = macho_load.slices(self.target.read_bytes())
        installer.cmd_rollback(self.app, True)
        remaining = macho_load.slices(self.target.read_bytes())
        for cpu, row in remaining.items():
            self.assertIn(EXTRA_LOAD, row['paths'])
            self.assertEqual(row['paths'], [p for p in previously[cpu]['paths'] if p != installer.LOAD_PATH])
        installer.verify_binary(self.target)
        self.assertFalse(self.payload.exists())
        self.assert_no_transaction_left()

    def test_uninstall_failure_restores_mounted_state(self):
        installer.cmd_install(self.app, True)
        installed = self.target.read_bytes()
        payload = self.payload.read_bytes()
        remove = installer.BundleTransaction.remove

        def fail_removing_backup(txn, path):
            if path == self.backup:
                raise OSError('simulated backup removal failure')
            remove(txn, path)

        with patch.object(installer.BundleTransaction, 'remove', fail_removing_backup):
            with self.assertRaisesRegex(OSError, 'backup removal failure'):
                installer.cmd_rollback(self.app, True)
        self.assertEqual(self.target.read_bytes(), installed)
        self.assertEqual(self.payload.read_bytes(), payload)
        self.assertTrue(self.backup.is_dir())
        self.assert_no_transaction_left()

    def test_status_marks_orphan_as_incomplete(self):
        self.payload.write_bytes(b'orphan')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            installer.cmd_status(self.app)
        self.assertIn('安装不完整', out.getvalue())
        self.assertIn(f'0/{len(macho_load.slices(self.original))}', out.getvalue())

    def test_running_target_not_modified(self):
        with patch.object(installer, 'require_resolve_closed', side_effect=RuntimeError('running')):
            with self.assertRaisesRegex(RuntimeError, 'running'):
                installer.cmd_install(self.app, True)
        self.assertEqual(self.target.read_bytes(), self.original)
        self.assertFalse(self.payload.exists())
        self.assert_no_transaction_left()


if __name__ == '__main__':
    unittest.main()
