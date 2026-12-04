#ifndef WIRED_CONFIGURATION_FIXTURE_H
#define WIRED_CONFIGURATION_FIXTURE_H
#include "../src/carplay_manager/profile/modes.h"
#include <string.h>
static struct dm_configuration wired_configuration_fixture(void) {
    struct dm_configuration c = {0};
    c.resolution = DM_RESOLUTION_1024;
    c.width = DM_PRESET_1024_WIDTH;
    c.height = DM_PRESET_1024_HEIGHT;
    c.physical_width = 188;
    c.physical_height = 88;
    c.input_features = DM_INPUT_KNOB;
    strcpy(c.name, "Wired host fixture");
    c.initial.kind = DM_COMMAND_MODES;
    c.initial.resources = DM_RESOURCE_COUNT;
    c.initial.resource[0] = (struct dm_resource_request){
        DM_SCREEN, DM_TAKE, DM_PRIORITY_LOW, DM_CONSTRAINT_LEVEL_1, DM_CONSTRAINT_LEVEL_1, 0};
    c.initial.resource[1] = (struct dm_resource_request){
        DM_AUDIO, DM_TAKE, DM_PRIORITY_LOW, DM_CONSTRAINT_LEVEL_1, DM_CONSTRAINT_LEVEL_1, 0};
    c.initial.apps = DM_APP_COUNT;
    c.initial.app[0] = (struct dm_app_request){DM_PHONE, 0, DM_SPEECH_NONE};
    c.initial.app[1] = (struct dm_app_request){DM_SPEECH, 0, DM_SPEECH_NONE};
    c.initial.app[2] = (struct dm_app_request){DM_NAVIGATION, 0, DM_SPEECH_NONE};
    return c;
}
#endif
