/* _NDSpire_loop.tns: starts _NDSpire_autotest.tns (beside it), and again each time it ends with AUTOTEST_AGAIN: the PC
 * has put a new one there and said "restart" (tools/calc_run.sh --update), so a new build needs no hand on the
 * calculator. Any other end (Esc, quit, left alone) ends this too. */
#include <libndls.h>
#include <nucleus.h>
#include <stdio.h>
#include <string.h>
#include "autotest_loop.h"

int main(int argc, char **argv)
{
    static char path[300], word[] = AUTOTEST_LOOP_ARG;
    char *args[] = { word, NULL };
    snprintf(path, sizeof path - 32, "%s", argc > 0 ? argv[0] : "");
    char *slash = strrchr(path, '/');
    strcpy(slash ? slash + 1 : path, "_NDSpire_autotest.tns");
    int rc;
    while ((rc = nl_exec(path, 1, args)) == AUTOTEST_AGAIN) { }
    if (rc == 0xDEAD) show_msgbox("ndspire autotest", "_NDSpire_autotest.tns could not be started.");
    return 0;
}
