/* Liveness probe: checks dcload still accepts and runs an upload. A wedged
 * console can keep answering ICMP, so ping alone proves nothing. */
#include <kos/init.h>
#include <stdio.h>
KOS_INIT_FLAGS(INIT_DEFAULT);
int main(int argc, char **argv) { (void)argc; (void)argv; printf("alive\n"); return 0; }
