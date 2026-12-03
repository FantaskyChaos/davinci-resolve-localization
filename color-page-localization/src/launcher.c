/* Minimal macOS 11.0+ Universal GUI launcher (x86_64 + arm64) that runs the bundled AppleScript via osascript. */
#include <libgen.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char *argv[]) {
    char raw_path[PATH_MAX];
    uint32_t size = (uint32_t)sizeof(raw_path);
    if (_NSGetExecutablePath(raw_path, &size) != 0) {
        fprintf(stderr, "ColorPageInstaller: failed to locate executable path\n");
        return 1;
    }

    char resolved_exe[PATH_MAX];
    if (!realpath(raw_path, resolved_exe)) {
        fprintf(stderr, "ColorPageInstaller: failed to resolve realpath\n");
        return 1;
    }

    char *dir = dirname(resolved_exe);
    if (!dir) {
        fprintf(stderr, "ColorPageInstaller: failed to determine bundle MacOS dir\n");
        return 1;
    }

    char raw_res_dir[PATH_MAX];
    int res_written = snprintf(raw_res_dir, sizeof(raw_res_dir), "%s/../Resources", dir);
    if (res_written <= 0 || (size_t)res_written >= sizeof(raw_res_dir)) {
        fprintf(stderr, "ColorPageInstaller: resource dir path too long\n");
        return 1;
    }

    char res_dir[PATH_MAX];
    if (!realpath(raw_res_dir, res_dir)) {
        fprintf(stderr, "ColorPageInstaller: failed to resolve Resources dir\n");
        return 1;
    }

    char script_path[PATH_MAX];
    int written = snprintf(
        script_path,
        sizeof(script_path),
        "%s/Scripts/installer_gui.applescript",
        res_dir
    );
    if (written <= 0 || (size_t)written >= sizeof(script_path)) {
        fprintf(stderr, "ColorPageInstaller: script path too long\n");
        return 1;
    }

    const char *extra = (argc >= 2 && strcmp(argv[1], "--selftest-paths") == 0) ? argv[1] : NULL;
    char *const args[] = {"/usr/bin/osascript", script_path, res_dir, (char *)extra, NULL};
    execv("/usr/bin/osascript", args);
    perror("ColorPageInstaller: execv /usr/bin/osascript failed");
    return 127;
}
