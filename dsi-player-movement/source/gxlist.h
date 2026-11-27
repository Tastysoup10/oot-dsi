// SPDX-License-Identifier: CC0-1.0
// Builder for packed DS geometry-command lists, sent with glCallList().
//
// glCallList() DMAs a list into the geometry FIFO and waits for it, so the
// CPU only pays for the transfer instead of issuing every vertex command
// itself. Packed format (GBATEK "DS 3D Geometry Commands"): the first word is
// the number of words that follow; then groups of one header word holding up
// to four command IDs (lowest byte first), each followed by its parameters.
#ifndef OOT_DSI_GXLIST_H
#define OOT_DSI_GXLIST_H

#include <nds.h>
#include <stdlib.h>

enum {
    GX_NOP = 0x00,
    GX_MTX_RESTORE = 0x14,  // 1 param: stack index
    GX_COLOR = 0x20,        // 1 param: RGB15
    GX_NORMAL = 0x21,       // 1 param: packed 10-bit x, y, z
    GX_TEXCOORD = 0x22,     // 1 param: t << 16 | s (t16)
    GX_VTX_16 = 0x23,       // 2 params: y << 16 | x, z (v16)
    GX_BEGIN_VTXS = 0x40,   // 1 param: primitive type
};

typedef struct {
    u32 *words;
    int count;      // words written, including the length word
    int capacity;
    int header;     // index of the current header word
    int slot;       // next command slot in the header (0-3)
} GxList;

// Capacity: worst case is six words per vertex (header + five parameters).
static inline int gx_list_init(GxList *l, int max_words)
{
    l->words = (u32 *)malloc((size_t)(max_words + 2) * sizeof(u32));
    l->capacity = max_words + 2;
    l->count = 1;   // word 0 holds the length
    l->slot = 0;
    l->header = 0;
    return l->words != NULL;
}

static inline void gx_cmd(GxList *l, u8 cmd, const u32 *params, int nparams)
{
    if (l->count + 1 + nparams > l->capacity)
        return;     // capacity is computed up front; never expected
    if (l->slot == 0) {
        l->header = l->count++;
        l->words[l->header] = 0;
    }
    l->words[l->header] |= (u32)cmd << (8 * l->slot);
    for (int i = 0; i < nparams; i++)
        l->words[l->count++] = params[i];
    l->slot = (l->slot + 1) & 3;
}

static inline void gx_cmd1(GxList *l, u8 cmd, u32 param) { gx_cmd(l, cmd, &param, 1); }

static inline void gx_vertex(GxList *l, s16 x, s16 y, s16 z)
{
    const u32 p[2] = { ((u32)(u16)y << 16) | (u16)x, (u16)z };
    gx_cmd(l, GX_VTX_16, p, 2);
}

// Finish the list (unused header slots are NOPs) and return it for glCallList.
static inline u32 *gx_list_finish(GxList *l)
{
    l->words[0] = (u32)(l->count - 1);
    return l->words;
}

#endif
