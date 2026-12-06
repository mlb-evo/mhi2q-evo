#ifndef TEST_EXIT_SCENE_NATIVE_TYPES_H
#define TEST_EXIT_SCENE_NATIVE_TYPES_H
/* Numeric outputs from saved-library execution, never a production data model. */
typedef struct {
    unsigned direction, lanes, arrow_count, layer_count;
    float entrance, outgoing, centers[5];
    unsigned directions[8], recommended;
    struct {
        unsigned position, count;
        float body[128][3], tip[3];
    } arrows[8];
    struct {
        unsigned source, texture, count, index_count;
        float positions[272][3], uv[272][2];
        unsigned short indices[768];
    } layers[27];
} native_exit_scene_t;
#endif
