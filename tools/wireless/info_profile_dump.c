/* Host-only export of the actual C profile for review and bundle validation. */
#include "../../src/carplay_manager/profile/info.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    struct bp_writer *writer;
    size_t size;
    int okay;
    if (argc != 5) {
        return 2;
    }
    enum carplay_info_transport transport;
    if (!strcmp(argv[4], "wireless")) {
        transport = CARPLAY_INFO_WIRELESS;
    } else if (!strcmp(argv[4], "wired")) {
        transport = CARPLAY_INFO_WIRED;
    } else {
        return 2;
    }
    writer = calloc(1, sizeof(*writer));
    if (!writer)
        return 1;
    /* Explicit host-only fixture, never compiled into the receiver. Runtime
     * profile values are supplied by HMI startService instead. */
    struct dm_configuration config = {0};
    config.resolution = DM_RESOLUTION_1024;
    config.width = DM_PRESET_1024_WIDTH;
    config.height = DM_PRESET_1024_HEIGHT;
    config.physical_width = 188;
    config.physical_height = 88;
    config.input_features = DM_INPUT_KNOB;
    strcpy(config.name, "MMI Wireless Diagnostic");
    config.initial.kind = DM_COMMAND_MODES;
    config.initial.resources = DM_RESOURCE_COUNT;
    config.initial.resource[0] = (struct dm_resource_request){
        DM_SCREEN, DM_TAKE, DM_PRIORITY_LOW, DM_CONSTRAINT_LEVEL_1, DM_CONSTRAINT_LEVEL_1, 0};
    config.initial.resource[1] = (struct dm_resource_request){
        DM_AUDIO, DM_TAKE, DM_PRIORITY_LOW, DM_CONSTRAINT_LEVEL_1, DM_CONSTRAINT_LEVEL_1, 0};
    config.initial.apps = DM_APP_COUNT;
    config.initial.app[0] = (struct dm_app_request){DM_PHONE, 0, DM_SPEECH_NONE};
    config.initial.app[1] = (struct dm_app_request){DM_SPEECH, 0, DM_SPEECH_NONE};
    config.initial.app[2] = (struct dm_app_request){DM_NAVIGATION, 0, DM_SPEECH_NONE};
    okay = carplay_info_build(writer, transport, argv[1],
                              transport == CARPLAY_INFO_WIRELESS ? argv[2] : NULL,
                              atoi(argv[3]) != 0, &config, &size);
    if (okay)
        okay = fwrite(writer->bytes, 1, size, stdout) == size;
    free(writer);
    return okay ? 0 : 1;
}
