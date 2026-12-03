import json
import tempfile
import unittest
import zipfile
from pathlib import Path

from resolve_template_localize import (
    GlossaryEntry,
    bilingual_filename,
    inventory,
    make_archive,
    rename_templates,
    load_name_overrides,
    validate_archive,
    target_is_sealed_read_only,
    formal_package_name,
)


class ResolveTemplateLocalizationTests(unittest.TestCase):
    def test_page_curl_filename_keeps_english_anchor(self):
        glossary = {"Page Curl": GlossaryEntry("Page Curl", "翻页")}
        target, missing = bilingual_filename(Path("Page Curl.setting"), glossary)
        self.assertEqual(target.name, "翻页丨Page Curl.setting")
        self.assertIsNone(missing)

    def test_formal_package_name(self):
        self.assertEqual(formal_package_name("21.1.1"), "Templates汉化版_21.1.1.drfx")
        self.assertEqual(formal_package_name("21.1.1", "custom"), "Templates汉化版_21.1.1_定制版.drfx")

    def test_unknown_filename_is_not_mutated(self):
        target, missing = bilingual_filename(Path("Unmapped.setting"), {})
        self.assertEqual(target.name, "Unmapped.setting")
        self.assertEqual(missing, "Unmapped")

    def test_archive_round_trip(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td) / "root"
            root.mkdir()
            (root / "Edit/Transitions").mkdir(parents=True)
            (root / "Edit/Transitions/Page Curl.setting").write_text('Name = "Curl Angle",\n', encoding="utf-8")
            glossary = {"Page Curl": GlossaryEntry("Page Curl", "翻页"), "Curl Angle": GlossaryEntry("Curl Angle", "卷曲角度")}
            log = []
            unknown = set()
            rename_templates(root, glossary, log, unknown)
            output = Path(td) / "out.drfx"
            make_archive(root, output)
            validate_archive(output)
            with zipfile.ZipFile(output) as zf:
                self.assertIn("Edit/Transitions/翻页丨Page Curl.setting", zf.namelist())
            self.assertEqual(inventory(root)["settings"], 1)

    def test_internal_structure_is_not_changed_by_localization(self):
        original = 'PageCurl = GroupOperator { SourceOp = "Merge2", Name = "Curl Angle", ActiveTool = "PageCurl" }'
        localized = 'PageCurl = GroupOperator { SourceOp = "Merge2", Name = "卷曲角度", ActiveTool = "PageCurl" }'
        import re
        field = re.compile(r'(?P<k>\b(?:Name|LINKS_Name|INPS_Name|LBLC_Name|Comments|Label|Caption|ToolTip|Description|Desc)\s*=\s*")(?P<v>(?:\\.|[^"\\])*)"')
        normalize = lambda value: field.sub(lambda m: m.group('k') + '<VISIBLE>"', value)
        self.assertEqual(normalize(original), normalize(localized))

    def test_same_english_name_can_be_overridden_by_category(self):
        overrides = {
            "Edit/Effects/Digital Glitch": GlossaryEntry("Digital Glitch", "数字故障")
        }
        target, missing = bilingual_filename(
            Path("Edit/Effects/数字故障·标题条丨Digital Glitch.setting"), {}, overrides
        )
        self.assertEqual(target.as_posix(), "Edit/Effects/数字故障丨Digital Glitch.setting")
        self.assertIsNone(missing)

    def test_sealed_target_is_detected_on_this_host(self):
        self.assertTrue(target_is_sealed_read_only(Path('/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/Fusion/Templates/Templates.drfx')))


if __name__ == "__main__":
    unittest.main()
