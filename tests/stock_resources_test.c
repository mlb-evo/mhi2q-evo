#include "../src/maneuver_render/stock_resources.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void invalid(const char *xml) {
    cr_stock_kdk_t *doc = NULL;
    assert(!cr_stock_kdk_parse(xml, strlen(xml), &doc));
    assert(!doc);
}
static void write_file(const char *root, const char *name, const void *data, size_t size) {
    char path[2048];
    FILE *file;
    assert(snprintf(path, sizeof(path), "%s/%s", root, name) < (int)sizeof(path));
    file = fopen(path, "wb");
    assert(file);
    assert(fwrite(data, 1, size, file) == size);
    assert(!fclose(file));
}
int main(int argc, char **argv) {
    static const char xml[] =
        "<?xml version='1.0'?>\n<ExitViewConfig>"
        "<!-- <size name='ArrowLineWidth' value='999'/> -->"
        "<size name='ArrowLineWidth' value='12'/>"
        "<texture name='RoadTexture' value=''/><texture name='MarkTexture' value='dash.png'/>"
        "<visibility name='GuardRails' value='0'/>"
        "<sizeArray name='LaneWidth' value='18 16 14 12 11 5 4.5'/>"
        "<colorArray name='RoadColorFaded' value='0x222d31 0x123456'/>"
        "<position z='300' name='CameraPosition' y='-430' x='0'/>"
        "<points2D name='Bounds' x0='0' y0='1' x1='2' y1='3' x2='4' y2='5' x3='6' y3='7'/>"
        "<bool name='Flag' value='0'/><number name='Count' value='1500'/>"
        "<float name='Scale' value='1e-1'/><floatArray name='Matrix' value='1 0 0 1'/>"
        "<varFloatArray name='Other' value='0.4 0 -300 600'/><color name='Color' value='0x528ADE'/>"
        "</ExitViewConfig><!-- trailing comment -->";
    static const unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0,    0,    0,    0x0d, 0x49, 0x48,
        0x44, 0x52, 0,    0,    0,    1,    0,    0,    0,    1,    8,    6,    0,    0,
        0,    0x1f, 0x15, 0xc4, 0x89, 0,    0,    0,    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xd0, 0,    0,    4,    0x81, 1,    0x80, 0x2c, 0x55,
        0xce, 0xb0, 0,    0,    0,    0,    0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
    const char *bad[] = {
        "<ExitViewConfig><size name='A' value='1'/><size name='A' value='2'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' name='B' value='1'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='nan'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='inf'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='1e100'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='1junk'/></ExitViewConfig>",
        "<ExitViewConfig><bool name='A' value='2'/></ExitViewConfig>",
        "<ExitViewConfig><visibility name='A' value='2'/></ExitViewConfig>",
        "<ExitViewConfig><visibility name='A' value='0 1'/></ExitViewConfig>",
        "<ExitViewConfig><number name='A' value='1.5'/></ExitViewConfig>",
        "<ExitViewConfig><color name='A' value='0x12345'/></ExitViewConfig>",
        "<ExitViewConfig><position name='A' x='0' y='0'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='1'></size></ExitViewConfig>",
        "<ExitViewConfig><unknown name='A' value='1'/></ExitViewConfig>",
        "<!DOCTYPE ExitViewConfig SYSTEM 'file:///no'><ExitViewConfig></ExitViewConfig>",
        "<ExitViewConfig><!-- unterminated</ExitViewConfig>",
        "<ExitViewConfig><!-- invalid -- comment --></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='&external;'/></ExitViewConfig>",
        "<ExitViewConfig><size name='A' value='1'junk='2'/></ExitViewConfig>",
        "<ExitViewConfig></Wrong>",
        "<ExitViewConfig></ExitViewConfig>extra"};
    cr_stock_kdk_t *doc = NULL;
    cr_stock_blob_t blob;
    cr_stock_image_t image;
    const cr_stock_kdk_entry_t *entry;
    size_t i;
    assert(argc == 3);
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    assert(doc->count == 14);
    entry = cr_stock_kdk_find(doc, "MarkTexture");
    assert(entry && entry->type == CR_STOCK_TEXTURE && !strcmp(entry->texture, "dash.png"));
    entry = cr_stock_kdk_find(doc, "RoadTexture");
    assert(entry && !entry->texture[0]);
    entry = cr_stock_kdk_find(doc, "GuardRails");
    assert(entry && entry->type == CR_STOCK_VISIBILITY && !entry->numbers[0]);
    entry = cr_stock_kdk_find(doc, "ArrowLineWidth");
    assert(entry && entry->type == CR_STOCK_SIZE && entry->numbers[0] == 12);
    entry = cr_stock_kdk_find(doc, "LaneWidth");
    assert(entry && entry->count == 7 && entry->numbers[6] == 4.5f);
    entry = cr_stock_kdk_find(doc, "RoadColorFaded");
    assert(entry && entry->colors[0] == 0x222d31 && entry->colors[1] == 0x123456);
    entry = cr_stock_kdk_find(doc, "CameraPosition");
    assert(entry && entry->numbers[1] == -430 && entry->numbers[2] == 300);
    entry = cr_stock_kdk_find(doc, "Bounds");
    assert(entry && entry->count == 8 && entry->numbers[7] == 7);
    assert(!cr_stock_kdk_find(doc, "missing"));
    cr_stock_kdk_free(doc);
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        invalid(bad[i]);
    }
    for (i = 1; i < (size_t)(strstr(xml, "</ExitViewConfig>") - xml) + strlen("</ExitViewConfig>");
         ++i) {
        doc = NULL;
        assert(!cr_stock_kdk_parse(xml, i, &doc));
    }
    assert(!cr_stock_kdk_parse(xml, sizeof(xml), &doc)); /* Embedded final NUL. */
    write_file(argv[1], "kdk.xml", xml, sizeof(xml) - 1);
    assert(cr_stock_kdk_load(argv[1], &doc));
    cr_stock_kdk_free(doc);
    write_file(argv[1], "original.png", png, sizeof(png));
    assert(cr_stock_resource_read(argv[1], "ORIGINAL.PNG", &blob));
    assert(blob.size == sizeof(png) && !memcmp(blob.data, png, sizeof(png)));
    cr_stock_blob_free(&blob);
    assert(cr_stock_resource_png(argv[1], "original.png", &image));
    assert(image.width == 1 && image.height == 1 && image.bytes == 4);
    assert(!memcmp(image.rgba, "\xff\0\0\x80", 4));
    cr_stock_image_free(&image);
    write_file(argv[1], "bad.png", png, 40);
    assert(!cr_stock_resource_png(argv[1], "bad.png", &image) && !image.rgba && !image.bytes);
    assert(!cr_stock_resource_png(argv[1], "kdk.xml", &image));
    {
        const char *names[] = {"../original.png",
                               "/original.png",
                               "C:\\original.png",
                               "x/../original.png",
                               "x//y",
                               "original.png/",
                               ""};
        for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            assert(!cr_stock_resource_read(argv[1], names[i], &blob) && !blob.data && !blob.size);
        }
    }
    assert(cr_stock_resource_read(argv[2], "exitviewconfig_210x153.evx", &blob));
    assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
    entry = cr_stock_kdk_find(doc, "BetweenMarkingTexture");
    assert(entry && entry->type == CR_STOCK_TEXTURE && !strcmp(entry->texture, "dash_210x153.png"));
    entry = cr_stock_kdk_find(doc, "CameraPosition");
    assert(entry && entry->count == 3 && entry->numbers[1] == -120 && entry->numbers[2] == 70);
    entry = cr_stock_kdk_find(doc, "GuardRails");
    assert(entry && entry->type == CR_STOCK_VISIBILITY && entry->count == 1 && !entry->numbers[0]);
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    return 0;
}
