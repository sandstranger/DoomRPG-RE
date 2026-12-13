#ifndef HWRENDER_H__
#define HWRENDER_H__

#include <SDL.h>

struct Render_s;

// The 3D view drawn by the GPU through SDL_Renderer (HwRender.c). The software renderer still decides everything: the
// BSP walk, the clipping per column, the sprites' runs; where it would fill a span of pixels, a textured strip goes into
// a list instead, which DoomCanvas_drawRGB draws. The list stands for the framebuffer: it persists until the next view
// is rendered, and the framebuffer's other writers (the weapon, the fade, the berserk tint, the menu's clear) add to it.

void HwRender_init(struct Render_s* render);
void HwRender_free(struct Render_s* render);
// The textures made of the level's media (and the plane atlases): out of date after the media or the palettes change
void HwRender_flushTextures(struct Render_s* render);

// A new view, render->pixels at (originX, originY) of the framebuffer
void HwRender_beginScene(struct Render_s* render, int originX, int originY);
// The framebuffer cleared (black)
void HwRender_clearScene(struct Render_s* render);

// Render_renderFloorAndCeilingSolidBG
void HwRender_solidBackground(struct Render_s* render);
// Render_spanPlane: a row of the textured floor (ceiling = 0) or ceiling, u/v in the software's 16.16 world units
void HwRender_planeRow(struct Render_s* render, int x, int y, int ceiling, int u, int v, int du, int dv, int count);
// A span function's column of a wall's or a sprite's media: x, y from render->pixels, v and step in 1/4096 texel, v
// from the top of the column (a wall's) or the sprite's row 0, with the mode and damage tint of the last
// Render_getSpanMode
void HwRender_wallColumn(struct Render_s* render, int mediaId, int x, int y, int column, int v, int step, int count);
void HwRender_spriteRun(struct Render_s* render, int mediaId, int x, int y, int column, int v, int step, int count);
// Render_fadeScreen, Render_setBerserkColor's tint
void HwRender_fade(struct Render_s* render, int fade);
void HwRender_berserk(struct Render_s* render);

// The list drawn: the framebuffer's 'src' at the screen's 'dst' (the same size), within the clip set
void HwRender_draw(struct Render_s* render, const SDL_Rect* src, const SDL_Rect* dst);

#endif
