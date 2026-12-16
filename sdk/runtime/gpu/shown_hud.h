// The shown part's 2D (app::SetShownHud): online, one player's part of a split screen (a full width strip, or a
// quarter) is stretched over the whole screen, and the 3D drawn into it is squashed to match (the title's projection).
// This keeps the 2D drawn into it, the HUD, at its own shape and size: each piece (a quad, a triangle, else the whole
// draw) inside the part is scaled by the part's size in each direction about the part's nearer edge, so a piece at the
// top keeps its distance from the top, one at the bottom from the bottom; a piece about the middle (0.35 to 0.65 of
// the way across: the crosshair) about its own centre. A piece against an edge of the part inside the frame (the
// split's middle line) is moved away from it by the title's margin (app::SetShownHud's inner). A piece most of the
// part's size (a fade, a scope's mask), or a big one reaching the part's centre (an overlay's quarter, a crosshair's
// arm), is left stretched with the 3D.
//
// A piece drawn for another player's part that reaches into this one (its centre elsewhere, or starting above or left
// of this part: a player's death effect running down into the next view) is left out of the picture; one covering
// the whole frame stays. app::SetShownMove moves a piece from another part first (the match clock, drawn only in the
// first view). Name tags (pieces app::SetShownTags marks: a vertex colour's alpha 254 of 255) are kept at their place,
// scaled about their own centre by the tag size, or left out.
//
// The titles batch their 2D (NightFire's text: every view's strings in one draw), so the pieces are told apart on the
// CPU as the vertices are assembled (gpu::Assemble, converted), and their positions moved there.
#pragma once

#include <algorithm>
#include <cmath>

#include "app/app.h"

namespace gpu {

struct PieceMove {
    float sx = 1, ox = 0, sy = 1, oy = 0;  // x' = x sx + ox, y' = y sy + oy
    bool hide = false;
    bool Moves() const { return hide || sx != 1 || ox != 0 || sy != 1 || oy != 0; }
};

// a piece's extent in console pixels (x left to right, y top to bottom), the frame gw x gh of them; tag: a name tag
// (its whole string's extent)
inline PieceMove ShownHudPiece(float left, float right, float top, float bottom, float gw, float gh, bool tag = false) {
    PieceMove m;
    float uv[4] = {0, 0, 1, 1}, rect[4], inner = 0;
    if (gh < 400 || !(bottom >= top) || !(right >= left)) return m;
    // the whole frame shown: only name tags change (their size, or left out)
    const bool own = app::ShownHud(uv, &inner);
    if (!own) {
        uv[0] = uv[1] = 0, uv[2] = uv[3] = 1, inner = 0;
        if (!tag) return m;
    }
    const float X0 = uv[0] * gw, X1 = X0 + uv[2] * gw, Y0 = uv[1] * gh, Y1 = Y0 + uv[3] * gh, W = X1 - X0, H = Y1 - Y0;
    const float kx = uv[2], ky = uv[3];  // the part's size: the stretch's inverse in each direction
    // a piece from another part moved into this one first
    float move[2] = {0, 0};
    const bool moving = app::ShownMove(rect, move);
    const float cx0 = (left + right) * 0.5f, cy0 = (top + bottom) * 0.5f;
    float dx = 0, dy = 0;
    if (moving && cx0 >= rect[0] * gw && cx0 <= rect[2] * gw && cy0 >= rect[1] * gh && cy0 <= rect[3] * gh)
        dx = move[0] * gw, dy = move[1] * gh;
    left += dx, right += dx, top += dy, bottom += dy;
    const float cx = (left + right) * 0.5f, cy = (top + bottom) * 0.5f;
    if (right - left >= gw * 0.95f && bottom - top >= gh * 0.95f) return m;          // the whole frame
    if (right <= X0 || left >= X1 || bottom <= Y0 || top >= Y1) return m;            // not in this part's picture
    // another part's: its centre elsewhere, or reaching in from above or the left
    if (cx < X0 || cx > X1 || cy < Y0 || cy > Y1 || (Y0 > 0.5f && top < Y0 - 2) || (X0 > 0.5f && left < X0 - 2)) {
        m.hide = true;
        return m;
    }
    if (tag) {
        float size = 1;
        if (!app::ShownTags(&size)) {
            m.hide = true;
            return m;
        }
        // in its place, at the tag size
        m.sx = kx * size, m.ox = cx - cx * m.sx + dx * m.sx;
        m.sy = ky * size, m.oy = cy - cy * m.sy + dy * m.sy;
        return m;
    }
    if (right - left > W * 0.6f || bottom - top > H * 0.6f) return m;  // this part's fade or mask
    // a piece of an overlay built about the part's centre (a scope's quarters and its crosshair's arms, a vision
    // mode's or a gadget's screen in halves or quarters): reaching the centre and not small, it stays with the 3D, as
    // its other pieces do; moved to their nearer edges they came apart in the middle
    const float pcx = (X0 + X1) * 0.5f, pcy = (Y0 + Y1) * 0.5f, near = 3;
    if (left <= pcx + near && right >= pcx - near && top <= pcy + near && bottom >= pcy - near &&
        (right - left >= W * 0.15f || bottom - top >= H * 0.15f))
        return m;
    // a crosshair's arm with a gap at the centre: a long bar along a centre line
    if ((top <= pcy && bottom >= pcy && right - left >= W * 0.1f) || (left <= pcx && right >= pcx && bottom - top >= H * 0.1f))
        return m;
    // app::SetShownHudProportional: the title placed the piece in the part as a full screen's place scaled; its size
    // follows about its top left
    if (app::ShownHudProportional()) {
        m.sx = kx, m.ox = (dx - left) * kx + left;
        m.sy = ky, m.oy = (dy - top) * ky + top;
        return m;
    }
    // per direction: about the nearer edge (inner ones kept a margin from), else the piece's own centre
    auto axis = [&](float c, float k, float edge0, float edge1, float full, float d, float& s, float& o) {
        if (k >= 0.999f) {
            s = 1, o = d;
            return;
        }
        const float t = (c - edge0) / (edge1 - edge0);
        float a = c, e = 0;
        if (t < 0.35f) {
            a = edge0;
            if (d == 0 && edge0 > 0.5f) e = inner * gh * k;
        } else if (t > 0.65f) {
            a = edge1;
            if (d == 0 && edge1 < full - 0.5f) e = -inner * gh * k;
        }
        // (v + d - a) k + a + e
        s = k, o = (d - a) * k + a + e;
    };
    axis(cx, kx, X0, X1, gw, dx, m.sx, m.ox);
    axis(cy, ky, Y0, Y1, gh, dy, m.sy, m.oy);
    return m;
}

}  // namespace gpu
