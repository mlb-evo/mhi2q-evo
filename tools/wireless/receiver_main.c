/* Offline/research executable adapter; shipping entry is carplay_manager. */
#include "../../src/carplay_manager/wlan/receiver.c"
#include "receiver_cli.h"

int main(int argc, char **argv) {
    return wlan_receiver_cli(argc, argv, NULL);
}
