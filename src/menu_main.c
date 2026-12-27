/* SPDX-License-Identifier: GPL-3.0-only
 * The menu service. It stays in RAM for as long as the Q2 is on, so it is a program of its own, without what only the tools need. */
#include "browse.h"
#include <sys/prctl.h>
int main(void)
{
    /* Nothing started from here, as FFmpeg and Weather, ever gets more rights than this program has, not even by starting
     * one that is marked to run as root. */
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    return menu_serve();
}
