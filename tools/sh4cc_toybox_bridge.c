/* Adapt Toybox's actual SHL1 argv to the pinned shecc resident bridge.
 * Keep the original compiler and its heap/stack checks unchanged.
 */
#include "shell_api.h"
#include <string.h>
#include <stddef.h>

_Static_assert(sizeof(struct shell_api) == 39 * 4, "SHL1 ABI size");
_Static_assert(offsetof(struct shell_api, shell_magic) == 23 * 4, "SHL1 ABI prefix");
_Static_assert(offsetof(struct shell_api, argv) == 27 * 4, "SHL1 argv");
extern int sh4cc_bridge_main(const uint32_t *api);

int edl_main(const struct edl_api *api)
{
    const struct shell_api *shell = shell_from_edl(api);
    if (!shell || shell->argc < 3 || shell->argc > 6 || !shell->argv)
        return 2;
    const char *args[8] = {"toybox", "sh4cc"};
    int n = 2, native = 1, target_seen = 0, opt_seen = 0, stats_seen = 0;
    for (int i = 1; i < shell->argc - 2; ++i) {
        const char *arg = shell->argv[i];
        if (!arg) return 2;
        if (!strcmp(arg, "--sh4-out") || !strcmp(arg, "--rv32-out")) {
            if (target_seen++) return 2;
            native = !strcmp(arg, "--sh4-out");
        } else if (!strcmp(arg, "-O0")) {
            if (opt_seen++) return 2;
            args[n++] = arg;
        } else if (!strcmp(arg, "--memory-stats")) {
            if (stats_seen++) return 2;
            args[n++] = arg;
        } else return 2;
    }
    if (native) args[n++] = "--sh4-out";
    if (!shell->argv[shell->argc - 2] || !shell->argv[shell->argc - 1])
        return 2;
    args[n++] = shell->argv[shell->argc - 2];
    args[n++] = shell->argv[shell->argc - 1];
    args[n] = NULL;
    struct shell_api adapted = *shell;
    adapted.argc = n;
    adapted.argv = args;
    return sh4cc_bridge_main((const uint32_t *)&adapted);
}
