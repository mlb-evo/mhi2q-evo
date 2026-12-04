#include "arm_intercepts.h"
#include <string.h>

struct prefix {
    uint32_t address, words[SI_ARM_ENTRY_WORDS];
    size_t size;
};
static const struct prefix prefixes[] = {
    {0x13e7a0, {0xe59030fc, 0xe92d4070}, 0xc0},  {0x16eee4, {0xe92d4ff0, 0xe24ddf55}, 0x7dc},
    {0x16cefc, {0xe92d45f0, 0xe24dd0c4}, 0x188}, {0x168f18, {0xe590c1b8, 0xe35c0000}, 0x64},
    {0x16ec80, {0xe92d47f0, 0xe1a08001}, 0x264}, {0x165348, {0xe92d4070, 0xe3a04000}, 0x2c},
    {0x165380, {0xe3520003, 0xe92d4070}, 0x30},  {0x165210, {0xe92d4010, 0xe3a03001}, 0x2c},
    {0x1651e0, {0xe92d4070, 0xe1a05001}, 0x28},  {0x165244, {0xe92d4070, 0xe1a05001}, 0x28},
    {0x165d04, {0xe92d4070, 0xe1a02001}, 0x38},  {0x1660e4, {0xe92d40f0, 0xe1a07000}, 0xb0},
    {0x1663a0, {0xe92d40f0, 0xe1a04000}, 0xc0},  {0x184a00, {0xe92d45f0, 0xe59f6144}, 0x160},
    {0x165668, {0xe92d41f0, 0xe59f413c}, 0x164}, {0x16625c, {0xe92d40f0, 0xe59f410c}, 0x13c},
    {0x169974, {0xe59021b8, 0xe92d41f0}, 0xcc},  {0x1651b0, {0xe92d4070, 0xe1a05001}, 0x28},
    {0x165274, {0xe92d4010, 0xe2514000}, 0x24},  {0x165328, {0xe92d4010, 0xe1a04001}, 0x20},
    {0x1652a0, {0xe92d4070, 0xe1a04001}, 0x2c},  {0x1652d4, {0xe92d4070, 0xe1a04001}, 0x2c},
    {0x18acd4, {0xe59f3030, 0xe59f2030}, 0x44},  {0x18aaf8, {0xe5d12000, 0xe59f30ec}, 0x110},
    {0x18ac50, {0xe92d4070, 0xe59f4038}, 0x50},  {0x1720f0, {0xe92d40f0, 0xe3510003}, 0x230},
    {0x17182c, {0xe92d41f0, 0xe3510003}, 0xa0},  {0x184b60, {0xe92d45f0, 0xe5908060}, 0x14c},
    {0x12d8f8, {0xe92d4070, 0xe1a04000}, 0x38},  {0x17cb48, {0xe92d4ff0, 0xe1a07000}, 0x678},
    {0x17b958, {0xe92d4ff0, 0xed2d8b02}, 0xfc8}, {0x183668, {0xe92d4ff0, 0xe24ddf61}, 0x8b4}};
typedef char
    prefix_count_must_match[sizeof(prefixes) / sizeof(prefixes[0]) == SI_ARM_INTERCEPT_LIMIT ? 1
                                                                                             : -1];
enum {
    SI_ARM_LITERAL_LOAD_R4 = 0xe59f4004u,
    SI_ARM_LITERAL_LOAD_R6 = 0xe59f6004u,
    SI_ARM_LITERAL_LOAD_R3 = 0xe59f3004u,
    SI_ARM_LITERAL_PAIR_R3 = 0xe59f3010u,
    SI_ARM_LITERAL_PAIR_R2 = 0xe59f2010u,
    SI_ARM_LITERAL_CONTINUATION = 0xe59ff004u
};
/* These exact second instructions load immutable words inside the fully
 * gated function body. Later PC arithmetic runs at the original continuation. */
static void trampoline(const struct si_arm_intercept *p, uint32_t code[SI_ARM_TRAMPOLINE_WORDS]) {
    size_t literal = 0;
    memset(code, 0, SI_ARM_TRAMPOLINE_BYTES);
    memcpy(code, p->expected, SI_ARM_ENTRY_BYTES);
    code[2] = SI_ARM_LOAD_PC_LITERAL;
    code[3] = p->source + SI_ARM_ENTRY_BYTES;
    switch (p->source) {
    case 0x18acd4:
        code[0] = SI_ARM_LITERAL_PAIR_R3;
        code[1] = SI_ARM_LITERAL_PAIR_R2;
        code[2] = SI_ARM_LITERAL_CONTINUATION;
        code[5] = p->source + SI_ARM_ENTRY_BYTES;
        memcpy(&code[6], p->expected + 0x38, sizeof(code[6]));
        memcpy(&code[7], p->expected + 0x3c, sizeof(code[7]));
        return;
    case 0x18aaf8:
        literal = 0xf8;
        code[1] = SI_ARM_LITERAL_LOAD_R3;
        break;
    case 0x18ac50:
        literal = 0x44;
        code[1] = SI_ARM_LITERAL_LOAD_R4;
        break;
    case 0x184a00:
        literal = 0x150;
        code[1] = SI_ARM_LITERAL_LOAD_R6;
        break;
    case 0x165668:
        literal = 0x148;
        code[1] = SI_ARM_LITERAL_LOAD_R4;
        break;
    case 0x16625c:
        literal = 0x118;
        code[1] = SI_ARM_LITERAL_LOAD_R4;
        break;
    }
    if (literal) {
        code[2] = SI_ARM_LITERAL_CONTINUATION;
        code[3] = 0;
        memcpy(&code[4], p->expected + literal, sizeof(code[4]));
        code[5] = p->source + SI_ARM_ENTRY_BYTES;
    }
}
static int overlaps(uint32_t a, size_t as, uint32_t b, size_t bs) {
    return (uint64_t)a < (uint64_t)b + bs && (uint64_t)b < (uint64_t)a + as;
}
static int check(const struct si_arm_intercept *p, const struct si_arm_patch_ops *ops, void *ctx) {
    unsigned char bytes[64];
    size_t i, at, size;
    const struct prefix *prefix = NULL;
    for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (prefixes[i].address == p->source)
            prefix = &prefixes[i];
    if (!prefix || !p->expected || p->size != prefix->size || !p->target || !p->trampoline ||
        ((p->source | p->target | p->trampoline) & (SI_ARM_WORD_BYTES - 1)) ||
        (uint64_t)p->trampoline + SI_ARM_TRAMPOLINE_BYTES > UINT32_MAX ||
        memcmp(p->expected, prefix->words, SI_ARM_ENTRY_BYTES))
        return 0;
    for (at = 0; at < p->size; at += size) {
        size = p->size - at;
        if (size > sizeof(bytes))
            size = sizeof(bytes);
        if (!ops->read(ctx, p->source + at, bytes, size) || memcmp(bytes, p->expected + at, size))
            return 0;
    }
    return 1;
}
int si_arm_intercepts_apply(const struct si_arm_intercept *p, size_t count,
                            const struct si_arm_patch_ops *ops, void *ctx) {
    size_t i, j, touched = 0;
    uint32_t code[SI_ARM_TRAMPOLINE_WORDS];
    int restored = 1;
    if (!p || !count || count > SI_ARM_INTERCEPT_LIMIT || !ops || !ops->read || !ops->write ||
        !ops->protect || !ops->sync)
        return SI_ARM_PATCH_REJECTED;
    for (i = 0; i < count; i++) {
        if (!check(&p[i], ops, ctx))
            return SI_ARM_PATCH_REJECTED;
        for (j = 0; j < count; j++) {
            if (overlaps(p[i].trampoline, SI_ARM_TRAMPOLINE_BYTES, p[j].source, p[j].size) ||
                overlaps(p[i].target, SI_ARM_WORD_BYTES, p[j].source, p[j].size) ||
                overlaps(p[i].target, SI_ARM_WORD_BYTES, p[j].trampoline,
                         SI_ARM_TRAMPOLINE_BYTES) ||
                (i != j && (p[i].source == p[j].source ||
                            overlaps(p[i].trampoline, SI_ARM_TRAMPOLINE_BYTES, p[j].trampoline,
                                     SI_ARM_TRAMPOLINE_BYTES))))
                return SI_ARM_PATCH_REJECTED;
        }
    }
    /* All original targets exist before the first entry can route to a hook. */
    for (i = 0; i < count; i++) {
        trampoline(&p[i], code);
        if (!ops->write(ctx, p[i].trampoline, code, sizeof(code)))
            return SI_ARM_PATCH_REJECTED; /* No entry touched. Unused arena can be unmapped. */
    }
    /* Multiple trampolines may share a page: finish all writes before RX. */
    for (i = 0; i < count; i++) {
        if (!ops->protect(ctx, p[i].trampoline, sizeof(code), 0) ||
            !ops->sync(ctx, p[i].trampoline, sizeof(code)))
            return SI_ARM_PATCH_REJECTED;
    }
    for (i = 0; i < count; i++) {
        code[0] = SI_ARM_LOAD_PC_LITERAL;
        code[1] = p[i].target;
        /* A refused writable mapping has not changed entry bytes. Do not
         * attempt a fictitious restore and report FATAL for an untouched page. */
        if (!ops->protect(ctx, p[i].source, SI_ARM_ENTRY_BYTES, 1))
            goto rollback;
        touched = i + 1; /* write may fail after changing a partial prefix. */
        if (!ops->write(ctx, p[i].source, code, SI_ARM_ENTRY_BYTES) ||
            !ops->protect(ctx, p[i].source, SI_ARM_ENTRY_BYTES, 0) ||
            !ops->sync(ctx, p[i].source, SI_ARM_ENTRY_BYTES))
            goto rollback;
    }
    return SI_ARM_PATCH_APPLIED;
rollback:
    while (touched) {
        i = --touched;
        if (!ops->protect(ctx, p[i].source, SI_ARM_ENTRY_BYTES, 1))
            restored = 0;
        else if (!ops->write(ctx, p[i].source, p[i].expected, SI_ARM_ENTRY_BYTES))
            restored = 0;
        if (!ops->protect(ctx, p[i].source, SI_ARM_ENTRY_BYTES, 0))
            restored = 0;
        if (!ops->sync(ctx, p[i].source, SI_ARM_ENTRY_BYTES))
            restored = 0;
    }
    return restored ? SI_ARM_PATCH_REJECTED : SI_ARM_PATCH_FATAL;
}
