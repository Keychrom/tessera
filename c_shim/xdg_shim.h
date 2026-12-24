#ifndef TESSERA_XDG_SHIM_H
#define TESSERA_XDG_SHIM_H

#include <stdint.h>
#include <stdbool.h>

int ts_xdg_init(struct ts_server *s);

/* Positioner constraint logic (pure, unit-testable). */
int ts_positioner_compute(const int32_t *size_wh, const int32_t *anchor_xywh,
                          uint32_t anchor, uint32_t gravity, uint32_t adj,
                          int32_t offset_x, int32_t offset_y,
                          int32_t parent_w, int32_t parent_h,
                          int32_t *out_x, int32_t *out_y,
                          int32_t *out_w, int32_t *out_h);

#endif
