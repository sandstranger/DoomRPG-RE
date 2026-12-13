// Doom RPG's 3D view drawn by the GPU through SDL_Renderer (see HwRender.h).
//
// What the software renderer filled pixel by pixel is drawn here as textured quads in the framebuffer's coordinates:
// - a wall's column: one quad 1 pixel wide, its texture column at the centre (u), v from the top to the bottom edge so
//   that pixel k's centre samples the software's texel (v + k * step) exactly (at 1:1);
// - a sprite's run (and the weapon's): the same, in a texture made of the sprite's runs;
// - a row of the textured floor/ceiling: one quad 1 pixel tall across, in an atlas of the plane's 32 x 32 cells of
//   64 x 64 texels (2048 x 2048, wrapped: the software masks the world coordinates the same way);
// - the solid floor/ceiling: untextured quads per run of equal colours.
// Textures: the media's 4 bit texels through their palette (and the damage tint of Render_getSpanMode, as a second
// texture), alpha 255 everywhere: coverage comes from the quads alone (the sprites' gaps get their column's nearest
// colour, against a sample landing a hair outside a run). The span modes become blend modes: 4/5/6 alpha 25/50/75%,
// 7 add, 8 reverse subtract, 9 (spectre) 75% of what is under plus noise; 1-3 (xor/or/and, unused) draw as 0.
// Quads sharing a texture and a blend mode in a row are one SDL_RenderGeometry call; a column next to a column with the
// same texels and rows grows into it.

#include <SDL.h>
#include <stdio.h>
#include <string.h>

#include "DoomRPG.h"
#include "DoomCanvas.h"
#include "Render.h"
#include "SDL_Video.h"
#include "HwRender.h"

#define WALL_W 64
#define WALL_H 128	// 64 rows, then the next column's (a doubled wall reads on, as the software's spans do)
#define PLANE_SIZE 2048
#define NOISE_SIZE 64
#define MAX_TINTS 8	// berserk tints in a row: the software's saturates by then (G and B halved, R + 8 each time)

typedef struct HwTexture_s {
	SDL_Texture* texture;
	int w, h;
} HwTexture_t;

typedef struct HwCmd_s {
	SDL_Texture* texture;	// NULL: the vertices' colours only
	SDL_BlendMode blend;
	int first;	// first vertex; 4 per quad
	int count;
} HwCmd_t;

typedef struct HwRender_s {
	HwTexture_t* walls[2];	// by media id: [1] with the damage tint
	HwTexture_t* sprites[2];
	int numWalls, numSprites;
	SDL_Texture* planes[2];	// floor, ceiling
	SDL_Texture* noise;

	// flushed textures the list may still draw with (a scene not rendered again since): destroyed when it is reset
	SDL_Texture** dead;
	int numDead, capDead;

	SDL_Vertex* verts;
	int numVerts, capVerts;
	HwCmd_t* cmds;
	int numCmds, capCmds;
	int* indices;	// 0 1 2 2 1 3 per quad, for every command
	int capIndices;
	SDL_Vertex* scratch;	// translated copies
	int capScratch;

	int originX, originY;
	int tints;
	SDL_BlendMode subMode, minMode;
	boolean subOk, minOk;
	// SDL_RenderGeometry refuses texture coordinates outside [0, 1] (SDL2's own; SDL3, which Android runs under
	// sdl2-compat, takes them: wrapped for power of two textures, else clamped): the planes' rows then split where they
	// wrap, the spans' half texel outside clamped
	boolean uvStrict;
} HwRender_t;

static void* HwGrow(void* p, int* cap, int need, size_t size)
{
	if (need <= *cap) {
		return p;
	}
	int n = *cap ? *cap : 256;
	while (n < need) {
		n *= 2;
	}
	void* q = SDL_realloc(p, (size_t)n * size);
	if (!q) {
		DoomRPG_Error("HwRender: out of memory");
	}
	*cap = n;
	return q;
}

static void HwKill(HwRender_t* hw, SDL_Texture* texture)
{
	if (texture) {
		hw->dead = HwGrow(hw->dead, &hw->capDead, hw->numDead + 1, sizeof(*hw->dead));
		hw->dead[hw->numDead++] = texture;
	}
}

static void HwBury(HwRender_t* hw)
{
	for (int i = 0; i < hw->numDead; i++) {
		SDL_DestroyTexture(hw->dead[i]);
	}
	hw->numDead = 0;
}

static SDL_Texture* HwMakeTexture(const Uint8* rgba, int w, int h)
{
	SDL_Texture* texture = SDL_CreateTexture(sdlVideo.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
	if (!texture) {
		printf("HwRender: texture %dx%d: %s\n", w, h, SDL_GetError());
		return NULL;
	}
	SDL_UpdateTexture(texture, NULL, rgba, w * 4);
	SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest);
	return texture;
}

static inline void HwPut565(Uint8* p, unsigned int c)
{
	const unsigned int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
	p[0] = (Uint8)((r << 3) | (r >> 2));
	p[1] = (Uint8)((g << 2) | (g >> 4));
	p[2] = (Uint8)((b << 3) | (b >> 2));
	p[3] = 255;
}

static inline SDL_Color HwColor565(unsigned int c)
{
	Uint8 p[4];
	HwPut565(p, c);
	return (SDL_Color) { p[0], p[1], p[2], 255 };
}

// A media's 16 colours, with Render_getSpanMode's damage tint if asked
static void HwPalette(Render_t* render, int palOffset, boolean damage, unsigned short out[16])
{
	for (int i = 0; i < 16; i++) {
		const int at = palOffset + i;
		unsigned int c = (at >= 0 && at < render->mediaPalettesLength) ? (unsigned short)render->mediaPalettes[at] : 0;
		if (damage) {
			unsigned int lo = (c & 0x1f) + 8, mid = ((c >> 5) & 0x3f) + 16, hi = ((c >> 11) & 0x1f) + 8;
			if (lo > 0x1f) { lo = 0x1f; }
			if (mid > 0x3f) { mid = 0x3f; }
			if (hi > 0x1f) { hi = 0x1f; }
			c = (hi << 11) | (mid << 5) | lo;
		}
		out[i] = (unsigned short)c;
	}
}

static inline int HwNibble(Render_t* render, int n)
{
	const int b = n >> 1;
	if (n < 0 || b >= render->mediaTexelsSize) {
		return 0;
	}
	return (render->mediaTexels[b] >> ((n & 1) << 2)) & 15;
}

// The table (as is, damaged) big enough for 'media'
static void HwSlot(HwTexture_t** table, int* num, int media)
{
	if (media < 0) {
		return;
	}
	if (media >= *num) {
		int n = *num ? *num : 256;
		while (n <= media) {
			n *= 2;
		}
		for (int v = 0; v < 2; v++) {
			HwTexture_t* t = SDL_realloc(table[v], (size_t)n * sizeof(HwTexture_t));
			if (!t) {
				DoomRPG_Error("HwRender: out of memory");
			}
			SDL_memset(t + *num, 0, (size_t)(n - *num) * sizeof(HwTexture_t));
			table[v] = t;
		}
		*num = n;
	}
}

static HwTexture_t* HwWall(Render_t* render, int media, boolean damage)
{
	HwRender_t* hw = render->hw;
	HwSlot(hw->walls, &hw->numWalls, media);
	if (media < 0) {
		return NULL;
	}
	HwTexture_t* t = &hw->walls[damage ? 1 : 0][media];
	if (!t->texture) {
		unsigned short pal[16];
		const int base = render->mediaTexelOffsets[media * 2];
		HwPalette(render, render->mediaTexelOffsets[media * 2 + 1], damage, pal);
		Uint8* px = SDL_malloc(WALL_W * WALL_H * 4);
		if (!px) {
			return NULL;
		}
		for (int r = 0; r < WALL_H; r++) {
			for (int c = 0; c < WALL_W; c++) {
				HwPut565(&px[(r * WALL_W + c) * 4], pal[HwNibble(render, base + c * 64 + r)]);
			}
		}
		t->texture = HwMakeTexture(px, WALL_W, WALL_H);
		t->w = WALL_W;
		t->h = WALL_H;
		SDL_free(px);
	}
	return t->texture ? t : NULL;
}

static HwTexture_t* HwSprite(Render_t* render, int media, boolean damage)
{
	HwRender_t* hw = render->hw;
	HwSlot(hw->sprites, &hw->numSprites, media);
	if (media < 0) {
		return NULL;
	}
	HwTexture_t* t = &hw->sprites[damage ? 1 : 0][media];
	if (!t->texture) {
		const short* shape = render->shapeData;
		const int head = render->mediaBitShapeOffsets[media * 2];
		const int texels = (shape[head] & 65535) | (shape[head + 1] << 16);
		int w = shape[head + 3] - shape[head + 2], h = 1;
		unsigned short pal[16];
		HwPalette(render, render->mediaBitShapeOffsets[media * 2 + 1], damage, pal);
		if (w < 1) {
			w = 1;
		}
		for (int c = 0; c < w; c++) {
			for (int k = head + shape[head + 4 + c] + 2; (shape[k] & 255) != 127; k += 2) {
				const int end = (shape[k] & 255) + (shape[k] >> 8);
				if (end > h) {
					h = end;
				}
			}
		}
		Uint8* px = SDL_calloc((size_t)w * h, 4);
		Uint8* set = SDL_calloc((size_t)w * h, 1);
		if (!px || !set) {
			SDL_free(px);
			SDL_free(set);
			return NULL;
		}
		for (int c = 0; c < w; c++) {
			for (int k = head + shape[head + 4 + c] + 2; (shape[k] & 255) != 127; k += 2) {
				const int row = shape[k] & 255, len = shape[k] >> 8, at = texels + shape[k + 1];
				for (int j = 0; j < len; j++) {
					HwPut565(&px[((row + j) * w + c) * 4], pal[HwNibble(render, at + j)]);
					set[(row + j) * w + c] = 1;
				}
			}
			// the gaps: the column's nearest colour above, else below (opaque: the quads cover the runs only)
			int last = -1;
			for (int r = 0; r < h; r++) {
				if (set[r * w + c]) {
					if (last < 0) {
						for (int q = 0; q < r; q++) {
							SDL_memcpy(&px[(q * w + c) * 4], &px[(r * w + c) * 4], 4);
						}
					}
					last = r;
				}
				else if (last >= 0) {
					SDL_memcpy(&px[(r * w + c) * 4], &px[(last * w + c) * 4], 4);
				}
				else {
					px[(r * w + c) * 4 + 3] = 255;
				}
			}
		}
		t->texture = HwMakeTexture(px, w, h);
		t->w = w;
		t->h = h;
		SDL_free(px);
		SDL_free(set);
	}
	return t->texture ? t : NULL;
}

// The floor's or the ceiling's cells in one texture: texel (X, Y) is the software's
// planeTextures[cell (Y >> 6, X >> 6)][(Y & 63) * 64 + (X & 63)]
static SDL_Texture* HwPlane(Render_t* render, int ceiling)
{
	HwRender_t* hw = render->hw;
	if (!hw->planes[ceiling]) {
		Uint8* px = SDL_malloc((size_t)PLANE_SIZE * PLANE_SIZE * 4);
		if (!px) {
			return NULL;
		}
		for (int cy = 0; cy < 32; cy++) {
			for (int cx = 0; cx < 32; cx++) {
				const short* cell = render->planeTextures[ceiling * 1024 + cy * 32 + cx];
				for (int y = 0; y < 64; y++) {
					Uint8* out = &px[(((size_t)cy * 64 + y) * PLANE_SIZE + cx * 64) * 4];
					for (int x = 0; x < 64; x++) {
						HwPut565(out + x * 4, cell ? (unsigned short)cell[y * 64 + x] : 0);
					}
				}
			}
		}
		hw->planes[ceiling] = HwMakeTexture(px, PLANE_SIZE, PLANE_SIZE);
		SDL_free(px);
	}
	return hw->planes[ceiling];
}

static inline float HwClamp01(float f)
{
	return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
}

// One quad, top-left/top-right/bottom-left/bottom-right; a column (u and v the same left and right) right next to the
// last one with the same texels, rows and colour makes it wider instead
static void HwQuad(HwRender_t* hw, SDL_Texture* texture, SDL_BlendMode blend, SDL_Color color,
	float x0, float y0, float x1, float y1, const float uv[8], boolean tint)
{
	HwCmd_t* cmd = hw->numCmds ? &hw->cmds[hw->numCmds - 1] : NULL;
	if (!tint) {
		hw->tints = 0;
	}
	if (!cmd || cmd->texture != texture || cmd->blend != blend) {
		hw->cmds = HwGrow(hw->cmds, &hw->capCmds, hw->numCmds + 1, sizeof(*hw->cmds));
		cmd = &hw->cmds[hw->numCmds++];
		cmd->texture = texture;
		cmd->blend = blend;
		cmd->first = hw->numVerts;
		cmd->count = 0;
	}
	else if (uv[0] == uv[2] && uv[1] == uv[3] && uv[4] == uv[6] && uv[5] == uv[7]) {
		SDL_Vertex* q = &hw->verts[hw->numVerts - 4];
		if (q[1].position.x == x0 && q[0].position.y == y0 && q[2].position.y == y1 &&
			q[0].tex_coord.x == uv[0] && q[0].tex_coord.y == uv[1] && q[1].tex_coord.x == uv[2] && q[1].tex_coord.y == uv[3] &&
			q[2].tex_coord.x == uv[4] && q[2].tex_coord.y == uv[5] && q[3].tex_coord.x == uv[6] && q[3].tex_coord.y == uv[7] &&
			q[0].color.r == color.r && q[0].color.g == color.g && q[0].color.b == color.b && q[0].color.a == color.a) {
			q[1].position.x = x1;
			q[3].position.x = x1;
			return;
		}
	}
	hw->verts = HwGrow(hw->verts, &hw->capVerts, hw->numVerts + 4, sizeof(*hw->verts));
	SDL_Vertex* v = &hw->verts[hw->numVerts];
	const float xs[4] = { x0, x1, x0, x1 }, ys[4] = { y0, y0, y1, y1 };
	for (int i = 0; i < 4; i++) {
		v[i].position.x = xs[i];
		v[i].position.y = ys[i];
		v[i].color = color;
		v[i].tex_coord.x = uv[i * 2];
		v[i].tex_coord.y = uv[i * 2 + 1];
	}
	hw->numVerts += 4;
	cmd->count += 4;
}

static void HwFill(HwRender_t* hw, SDL_BlendMode blend, SDL_Color color, int x, int y, int w, int h, boolean tint)
{
	static const float none[8] = { 0 };
	HwQuad(hw, NULL, blend, color, (float)x, (float)y, (float)(x + w), (float)(y + h), none, tint);
}

void HwRender_init(Render_t* render)
{
	HwRender_t* hw = SDL_calloc(1, sizeof(HwRender_t));
	if (!hw) {
		DoomRPG_Error("HwRender: out of memory");
	}
	render->hw = hw;

	SDL_BlendMode old;
	SDL_GetRenderDrawBlendMode(sdlVideo.renderer, &old);
	hw->subMode = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_REV_SUBTRACT,
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
	hw->minMode = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MINIMUM,
		SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
	hw->subOk = SDL_SetRenderDrawBlendMode(sdlVideo.renderer, hw->subMode) == 0;
	hw->minOk = SDL_SetRenderDrawBlendMode(sdlVideo.renderer, hw->minMode) == 0;
	SDL_SetRenderDrawBlendMode(sdlVideo.renderer, old);

	// the spectre's noise: the software adds 0..7 (of 31) to 75% of what is under; drawn at alpha 25%: 4 times that
	Uint8* px = SDL_malloc(NOISE_SIZE * NOISE_SIZE * 4);
	if (px) {
		Uint32 seed = 0x2545F491u;
		for (int i = 0; i < NOISE_SIZE * NOISE_SIZE; i++) {
			seed = seed * 1664525u + 1013904223u;
			const int n = (int)(seed >> 29);
			const Uint8 g = (Uint8)((4 * n * 255 + 15) / 31);
			px[i * 4 + 0] = g;
			px[i * 4 + 1] = g;
			px[i * 4 + 2] = g;
			px[i * 4 + 3] = 255;
		}
		hw->noise = HwMakeTexture(px, NOISE_SIZE, NOISE_SIZE);
		SDL_free(px);
	}

	// texture coordinates outside [0, 1] taken? (an invisible triangle: alpha 0, blended)
	if (hw->noise) {
		SDL_Vertex t[3];
		SDL_memset(t, 0, sizeof(t));
		t[1].position.x = 1.0f;
		t[2].position.y = 1.0f;
		t[0].tex_coord.x = -1.0f;
		t[1].tex_coord.x = 2.0f;
		t[2].tex_coord.y = 2.0f;
		SDL_SetTextureBlendMode(hw->noise, SDL_BLENDMODE_BLEND);
		hw->uvStrict = SDL_RenderGeometry(sdlVideo.renderer, hw->noise, t, 3, NULL, 0) != 0;
	}
	printf("HwRender: the 3D view on the GPU (SDL_Renderer); reverse subtract %s, minimum %s, texture coordinates %s\n",
		hw->subOk ? "on" : "off", hw->minOk ? "on" : "off", hw->uvStrict ? "within [0, 1] only" : "any");
}

void HwRender_flushTextures(Render_t* render)
{
	HwRender_t* hw = render->hw;
	if (!hw) {
		return;
	}
	for (int v = 0; v < 2; v++) {
		for (int i = 0; i < hw->numWalls; i++) {
			HwKill(hw, hw->walls[v][i].texture);
		}
		for (int i = 0; i < hw->numSprites; i++) {
			HwKill(hw, hw->sprites[v][i].texture);
		}
		SDL_free(hw->walls[v]);
		SDL_free(hw->sprites[v]);
		hw->walls[v] = NULL;
		hw->sprites[v] = NULL;
		HwKill(hw, hw->planes[v]);
		hw->planes[v] = NULL;
	}
	hw->numWalls = 0;
	hw->numSprites = 0;
}

void HwRender_free(Render_t* render)
{
	HwRender_t* hw = render->hw;
	if (!hw) {
		return;
	}
	HwRender_flushTextures(render);
	HwKill(hw, hw->noise);
	HwBury(hw);
	SDL_free(hw->dead);
	SDL_free(hw->verts);
	SDL_free(hw->cmds);
	SDL_free(hw->indices);
	SDL_free(hw->scratch);
	SDL_free(hw);
	render->hw = NULL;
}

void HwRender_beginScene(Render_t* render, int originX, int originY)
{
	HwRender_t* hw = render->hw;
	hw->numVerts = 0;
	hw->numCmds = 0;
	hw->tints = 0;
	hw->originX = originX;
	hw->originY = originY;
	HwBury(hw);
}

void HwRender_clearScene(Render_t* render)
{
	HwRender_t* hw = render->hw;
	hw->numVerts = 0;
	hw->numCmds = 0;
	hw->tints = 0;
	HwBury(hw);
}

void HwRender_solidBackground(Render_t* render)
{
	HwRender_t* hw = render->hw;
	const int half = render->screenHeight >> 1;
	for (int part = 0; part < 2; part++) {
		const short* colors = part ? render->floorColor : render->ceilingColor;
		const int y = render->screenY + (part ? half : 0), h = part ? render->screenHeight - half : half;
		if (h <= 0) {
			continue;
		}
		for (int x = 0; x < render->screenWidth;) {
			int end = x + 1;
			while (end < render->screenWidth && colors[end] == colors[x]) {
				end++;
			}
			HwFill(hw, SDL_BLENDMODE_NONE, HwColor565((unsigned short)colors[x]), render->screenX + x, y, end - x, h, false);
			x = end;
		}
	}
}

void HwRender_planeRow(Render_t* render, int x, int y, int ceiling, int u, int v, int du, int dv, int count)
{
	HwRender_t* hw = render->hw;
	if (count <= 0) {
		return;
	}
	SDL_Texture* plane = HwPlane(render, ceiling);
	if (!plane) {
		return;
	}
	// pixel k is the software's texel ((u + k * du) >> 16) & 2047: the quad's edges half a pixel out from the first and
	// the last centre, plus half a 16.16 unit, which keeps every sample between the software's grid points
	const double s = 1.0 / 65536.0, n = 1.0 / PLANE_SIZE;
	const double uL = ((double)((Uint32)u & 0x7FFFFFF) - 0.5 * du + 0.5) * s;
	const double vL = ((double)((Uint32)v & 0x7FFFFFF) - 0.5 * dv + 0.5) * s;
	const double ddu = du * s, ddv = dv * s;
	const float x0 = (float)(hw->originX + x), y0 = (float)(hw->originY + y);
	const SDL_Color white = { 255, 255, 255, 255 };

	if (!hw->uvStrict) {
		const double uR = uL + ddu * count, vR = vL + ddv * count;
		const float uv[8] = { (float)(uL * n), (float)(vL * n), (float)(uR * n), (float)(vR * n),
			(float)(uL * n), (float)(vL * n), (float)(uR * n), (float)(vR * n) };
		HwQuad(hw, plane, SDL_BLENDMODE_NONE, white, x0, y0, x0 + (float)count, y0 + 1.0f, uv, false);
		return;
	}
	// in pieces within one period of the atlas each (cut at fractions of a pixel: each pixel's centre is in one)
	for (double t = 0.0; t < count;) {
		const double tm = t + 1e-4, pu = SDL_floor((uL + ddu * tm) / PLANE_SIZE), pv = SDL_floor((vL + ddv * tm) / PLANE_SIZE);
		double t1 = count;
		if (ddu > 0.0) { t1 = SDL_min(t1, ((pu + 1.0) * PLANE_SIZE - uL) / ddu); }
		if (ddu < 0.0) { t1 = SDL_min(t1, (pu * PLANE_SIZE - uL) / ddu); }
		if (ddv > 0.0) { t1 = SDL_min(t1, ((pv + 1.0) * PLANE_SIZE - vL) / ddv); }
		if (ddv < 0.0) { t1 = SDL_min(t1, (pv * PLANE_SIZE - vL) / ddv); }
		if (t1 <= t) {
			t1 = SDL_min((double)count, t + 1e-3);
		}
		const float ua = HwClamp01((float)((uL + ddu * t) * n - pu)), va = HwClamp01((float)((vL + ddv * t) * n - pv));
		const float ub = HwClamp01((float)((uL + ddu * t1) * n - pu)), vb = HwClamp01((float)((vL + ddv * t1) * n - pv));
		const float uv[8] = { ua, va, ub, vb, ua, va, ub, vb };
		HwQuad(hw, plane, SDL_BLENDMODE_NONE, white, x0 + (float)t, y0, x0 + (float)t1, y0 + 1.0f, uv, false);
		t = t1;
	}
}

// A span: x, y from render->pixels, the texture's column, v and step in 1/4096 texel, in the last span mode
static void HwSpan(Render_t* render, const HwTexture_t* t, int x, int y, int column, int v, int step, int count)
{
	HwRender_t* hw = render->hw;
	SDL_Texture* texture = t->texture;
	SDL_BlendMode blend = SDL_BLENDMODE_NONE;
	SDL_Color color = { 255, 255, 255, 255 };
	float uv[8];
	const float x0 = (float)(hw->originX + x), y0 = (float)(hw->originY + y);

	switch (render->hwMode) {
		case 4: blend = SDL_BLENDMODE_BLEND; color.a = 64; break;
		case 5: blend = SDL_BLENDMODE_BLEND; color.a = 128; break;
		case 6: blend = SDL_BLENDMODE_BLEND; color.a = 192; break;
		case 7: blend = SDL_BLENDMODE_ADD; break;
		case 8:
			if (hw->subOk) {
				blend = hw->subMode;
			}
			else {
				blend = SDL_BLENDMODE_BLEND;
				color.a = 128;
			}
			break;
		case 9: {
			// the spectre: 75% of what is under, plus noise; the texture's colours are not drawn
			if (!hw->noise) {
				return;
			}
			const int rnd = DoomRPG_randNextByte(&render->doomRpg->random);
			const float u = ((float)(rnd & (NOISE_SIZE - 1)) + 0.5f) / NOISE_SIZE;
			const float vt = (float)((rnd * 7) & (NOISE_SIZE - 1)) / NOISE_SIZE;
			const float vb = hw->uvStrict ? 1.0f : vt + (float)count / NOISE_SIZE;
			const float noise[8] = { u, vt, u, vt, u, vb, u, vb };
			color.a = 64;
			HwQuad(hw, hw->noise, SDL_BLENDMODE_BLEND, color, x0, y0, x0 + 1.0f, y0 + (float)count, noise, false);
			return;
		}
		default: break;
	}

	// pixel k's centre samples (v + k * step) / 4096 texels: the edges half a step out, plus half a 1/4096 unit, which
	// keeps every sample between the software's grid points
	const double vt = ((double)v - 0.5 * step + 0.5) / 4096.0, vb = vt + (double)step * count / 4096.0;
	const float u = ((float)column + 0.5f) / (float)t->w;
	uv[0] = u; uv[1] = (float)(vt / t->h);
	uv[2] = u; uv[3] = uv[1];
	uv[4] = u; uv[5] = (float)(vb / t->h);
	uv[6] = u; uv[7] = uv[5];
	if (hw->uvStrict) {
		uv[1] = uv[3] = HwClamp01(uv[1]);
		uv[5] = uv[7] = HwClamp01(uv[5]);
	}
	HwQuad(hw, texture, blend, color, x0, y0, x0 + 1.0f, y0 + (float)count, uv, false);
}

void HwRender_wallColumn(Render_t* render, int mediaId, int x, int y, int column, int v, int step, int count)
{
	if (count <= 0) {
		return;
	}
	const HwTexture_t* t = HwWall(render, mediaId, render->hwDamage);
	if (t) {
		HwSpan(render, t, x, y, column, v, step, count);
	}
}

void HwRender_spriteRun(Render_t* render, int mediaId, int x, int y, int column, int v, int step, int count)
{
	if (count <= 0) {
		return;
	}
	const HwTexture_t* t = HwSprite(render, mediaId, render->hwDamage);
	if (t) {
		HwSpan(render, t, x, y, column, v, step, count);
	}
}

void HwRender_fade(Render_t* render, int fade)
{
	HwRender_t* hw = render->hw;
	const unsigned int r = (unsigned int)(fade >> 3) & 31, g = (unsigned int)(fade >> 2) & 63;
	if (hw->minOk) {
		// each channel down to the fade's
		HwFill(hw, hw->minMode, HwColor565((r << 11) | (g << 5) | r), render->screenX, render->screenY,
			render->screenWidth, render->screenHeight, false);
	}
	else {
		const Uint8 f = (Uint8)fade;
		HwFill(hw, SDL_BLENDMODE_MOD, (SDL_Color) { f, f, f, 255 }, render->screenX, render->screenY,
			render->screenWidth, render->screenHeight, false);
	}
}

void HwRender_berserk(Render_t* render)
{
	HwRender_t* hw = render->hw;
	if (hw->tints >= MAX_TINTS) {
		return;
	}
	// G and B halved, R + 8 (of 31)
	HwFill(hw, SDL_BLENDMODE_MOD, (SDL_Color) { 255, 128, 128, 255 }, hw->originX, hw->originY,
		render->screenWidth, render->screenHeight, true);
	HwFill(hw, SDL_BLENDMODE_ADD, (SDL_Color) { 66, 0, 0, 255 }, hw->originX, hw->originY,
		render->screenWidth, render->screenHeight, true);
	hw->tints++;
}

void HwRender_draw(Render_t* render, const SDL_Rect* src, const SDL_Rect* dst)
{
	HwRender_t* hw = render->hw;
	SDL_Renderer* renderer = sdlVideo.renderer;
	const float tx = (float)(dst->x - src->x), ty = (float)(dst->y - src->y);
	SDL_Rect clip = *dst, old = { 0 };
	const SDL_bool clipped = SDL_RenderIsClipEnabled(renderer);
	SDL_BlendMode oldBlend;

	if (!hw->numCmds || dst->w <= 0 || dst->h <= 0) {
		return;
	}
	if (clipped) {
		SDL_RenderGetClipRect(renderer, &old);
		if (!SDL_IntersectRect(&clip, &old, &clip)) {
			return;
		}
	}
	SDL_RenderSetClipRect(renderer, &clip);
	SDL_GetRenderDrawBlendMode(renderer, &oldBlend);

	for (int i = 0; i < hw->numCmds; i++) {
		const HwCmd_t* cmd = &hw->cmds[i];
		const SDL_Vertex* verts = &hw->verts[cmd->first];
		const int quads = cmd->count / 4;
		if (quads * 6 > hw->capIndices) {
			hw->indices = HwGrow(hw->indices, &hw->capIndices, quads * 6, sizeof(int));
			for (int q = 0; q < hw->capIndices / 6; q++) {
				int* ix = &hw->indices[q * 6];
				ix[0] = q * 4; ix[1] = q * 4 + 1; ix[2] = q * 4 + 2;
				ix[3] = q * 4 + 2; ix[4] = q * 4 + 1; ix[5] = q * 4 + 3;
			}
		}
		if (tx != 0.0f || ty != 0.0f) {
			hw->scratch = HwGrow(hw->scratch, &hw->capScratch, cmd->count, sizeof(*hw->scratch));
			for (int k = 0; k < cmd->count; k++) {
				hw->scratch[k] = verts[k];
				hw->scratch[k].position.x += tx;
				hw->scratch[k].position.y += ty;
			}
			verts = hw->scratch;
		}
		if (cmd->texture) {
			SDL_SetTextureBlendMode(cmd->texture, cmd->blend);
		}
		else {
			SDL_SetRenderDrawBlendMode(renderer, cmd->blend);
		}
		SDL_RenderGeometry(renderer, cmd->texture, verts, cmd->count, hw->indices, quads * 6);
	}

	SDL_SetRenderDrawBlendMode(renderer, oldBlend);
	if (clipped) {
		SDL_RenderSetClipRect(renderer, &old);
	}
	else {
		SDL_RenderSetClipRect(renderer, NULL);
	}
}
