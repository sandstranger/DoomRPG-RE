

//Using SDL and standard IO
#include <SDL.h>
#include <SDL_mixer.h>
#include <stdio.h>
#include <fluidsynth.h>

#include "DoomRPG.h"
#include "Game.h"
#include "SDL_Video.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdbool.h>

SDLVideo_t sdlVideo;
SDLController_t sdlController;
FluidSynth_t fluidSynth;

#ifdef ANDROID
SDLVidModes_t *sdlVideoModes;
int generatedVideoModsCount;
static int g_screenWidth = -1;
static int g_screenHeight = -1;
static bool g_useGLES2_0 = false;
static bool g_recalculateScreenResolutions = true;
extern char *g_pathToSDLControllerDB;
#else
SDLVidModes_t sdlVideoModes[14] =
{
	{128, 128},
	{128, 160},
	{160, 128},
	{176, 208},
	{176, 220},
	{220, 176},
	{240, 320},
	{320, 200},
	{320, 240},
	{352, 416},
	{416, 352},
	{640, 360},
	{640, 480},
	{800, 600}
};
#endif

#ifdef ANDROID
#define MIN_WIDTH 100
#define MIN_HEIGHT 60

// (all set on the java side's thread and read on the game's: atomically)
__attribute__((used)) __attribute__((visibility("default")))
void setScreenResolution (const int screenWidth, const int screenHeight){
    __atomic_store_n(&g_screenWidth, screenWidth, __ATOMIC_RELAXED);
    __atomic_store_n(&g_screenHeight, screenHeight, __ATOMIC_RELAXED);
}

__attribute__((used)) __attribute__((visibility("default")))
void setRecalculateScreenResolutionsState (const int recalculateScreenResolutions){ // (an int: JNA passes a java 'boolean' as a 32 bit int)
    __atomic_store_n(&g_recalculateScreenResolutions, recalculateScreenResolutions != 0, __ATOMIC_RELAXED);
}

__attribute__((used)) __attribute__((visibility("default")))
void setUseGLES2_0State (const int useGLES2_0){   // (an int: JNA passes a java 'boolean' as a 32 bit int)
    __atomic_store_n(&g_useGLES2_0, useGLES2_0 != 0, __ATOMIC_RELAXED);
}

int isDuplicate(SDLVidModes_t* modes, int count, int w, int h) {
    for (int i = 0; i < count; i++) {
        if (modes[i].width == w && modes[i].height == h) return 1;
    }
    return 0;
}

SDLVidModes_t* generateVideoModes(int nativeWidth, int nativeHeight, int* outCount, int includeOriginal) {
    int capacity = 32;
    int count = 0;
    SDLVidModes_t* modes = (SDLVidModes_t*)malloc(capacity * sizeof(SDLVidModes_t));
    if (!modes) {
        perror("malloc failed");
        *outCount = 0;
        return NULL;
    }

    double div = 6.0;
    double minDiv = 1.0;
    double step = 0.1;

    while (div >= minDiv) {
        int w = (int)(nativeWidth / div);
        int h = (int)(nativeHeight / div);

        if (w < MIN_WIDTH || h < MIN_HEIGHT) {
            div -= step;
            continue;
        }

        if (!isDuplicate(modes, count, w, h)) {
            if (count >= capacity) {
                capacity *= 2;
                SDLVidModes_t* tmp = (SDLVidModes_t*)realloc(modes, capacity * sizeof(SDLVidModes_t));
                if (!tmp) {
                    perror("realloc failed");
                    free(modes);
                    *outCount = 0;
                    return NULL;
                }
                modes = tmp;
            }
            modes[count].width = w;
            modes[count].height = h;
            count++;
        }

        div -= step;
    }

    if (includeOriginal) {
        if (!isDuplicate(modes, count, nativeWidth, nativeHeight)) {
            if (count >= capacity) {
                capacity += 1;
                SDLVidModes_t* tmp = (SDLVidModes_t*)realloc(modes, capacity * sizeof(SDLVidModes_t));
                if (!tmp) {
                    perror("realloc failed");
                    free(modes);
                    *outCount = 0;
                    return NULL;
                }
                modes = tmp;
            }
            modes[count].width = nativeWidth;
            modes[count].height = nativeHeight;
            count++;
        }
    }

    *outCount = count;
    return modes;
}
#endif

// The gamepads. Every connected one is open and they play as one: the launcher's on-screen stick is a virtual gamepad next to a
// real one. A raw joystick (one SDL has no mapping for) is read only while there is no gamepad at all.
static void ClosePad(SDLPad_t* pad)
{
	if (pad->haptic) {
		SDL_HapticClose(pad->haptic);
	}
	if (pad->controller) {
		SDL_GameControllerClose(pad->controller);	// (its joystick with it)
	}
	else if (pad->joystick) {
		SDL_JoystickClose(pad->joystick);
	}
	SDL_memset(pad, 0, sizeof(*pad));
}

static void OpenPad(int deviceId, boolean asController)
{
	const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(deviceId);
	SDLPad_t* pad = NULL;

	for (int i = 0; i < MAX_PADS; ++i) {
		if (!sdlController.pads[i].joystick) {
			pad = pad ? pad : &sdlController.pads[i];
		}
		else if (sdlController.pads[i].id == id) {
			return;
		}
	}
	if (!pad) {
		return;
	}

	if (asController) {
		pad->controller = SDL_GameControllerOpen(deviceId);
		pad->joystick = pad->controller ? SDL_GameControllerGetJoystick(pad->controller) : NULL;
	}
	else {
		pad->joystick = SDL_JoystickOpen(deviceId);
		if (pad->joystick && SDL_JoystickIsHaptic(pad->joystick)) {
			pad->haptic = SDL_HapticOpenFromJoystick(pad->joystick);
			if (pad->haptic && SDL_HapticRumbleInit(pad->haptic) < 0) {
				SDL_HapticClose(pad->haptic);
				pad->haptic = NULL;
			}
		}
	}
	if (!pad->joystick) {
		printf("Warning: Unable to open a gamepad! SDL Error: %s\n", SDL_GetError());
		ClosePad(pad);
		return;
	}
	pad->id = SDL_JoystickInstanceID(pad->joystick);
}

static boolean IsRemote(const char* name)
{
	return name && (strstr(name, "remote") || strstr(name, "AOSP") || strstr(name, "TV") || strstr(name, "input"));
}

void SDL_CloseGamepads(void)
{
	for (int i = 0; i < MAX_PADS; ++i) {
		ClosePad(&sdlController.pads[i]);
	}
}

// Closes the pads that are gone and opens the new ones; the others stay as they are
void SDL_RescanGamepads(void)
{
	const int numJoysticks = SDL_NumJoysticks();
	boolean haveController = false;

	for (int i = 0; i < numJoysticks; ++i) {
		if (SDL_IsGameController(i) && !IsRemote(SDL_GameControllerNameForIndex(i))) {
			haveController = true;
		}
	}
	for (int i = 0; i < MAX_PADS; ++i) {
		SDLPad_t* pad = &sdlController.pads[i];
		if (pad->joystick && (!SDL_JoystickGetAttached(pad->joystick) || (haveController && !pad->controller))) {
			ClosePad(pad);
		}
	}
	for (int i = 0; i < numJoysticks; ++i) {
		const boolean isController = SDL_IsGameController(i) ? true : false;
		if (isController == haveController && !IsRemote(isController ? SDL_GameControllerNameForIndex(i) : SDL_JoystickNameForIndex(i))) {
			OpenPad(i, isController);
		}
	}
}

boolean SDL_HasGamepad(void)
{
	for (int i = 0; i < MAX_PADS; ++i) {
		if (sdlController.pads[i].joystick) {
			return true;
		}
	}
	return false;
}

void SDL_RumbleGamepads(int ms)
{
	for (int i = 0; i < MAX_PADS; ++i) {
		SDLPad_t* pad = &sdlController.pads[i];
		// Use game controller
		if (pad->controller) {
			SDL_GameControllerRumble(pad->controller, 0, 0, 1); // Stop
			SDL_GameControllerRumble(pad->controller, 0xFFFF, 0xFFFF, ms);
		}
		// Use haptics
		else if (pad->haptic) {
			SDL_HapticRumbleStop(pad->haptic);
			SDL_HapticRumblePlay(pad->haptic, 1.0f, ms);
		}
	}
}

void SDL_InitVideo(void)
{
	Uint32 flags;
	int video_w, video_h;

	SDL_memset(&sdlVideo, 0, sizeof(sdlVideo));
	SDL_memset(&sdlController, 0, sizeof(sdlController));

	// Default
//	sdlVideo.fullScreen = false;
#ifndef ANDROID
	sdlVideo.resolutionIndex = 8;
    sdlVideo.displaySoftKeys = true;
	sdlVideo.vSync = false;
	sdlVideo.integerScaling = true;
#else
    sdlVideo.displaySoftKeys = false;
    sdlVideo.vSync = true;
    sdlVideo.integerScaling = false;

    sdlVideoModes = generateVideoModes(__atomic_load_n(&g_screenWidth, __ATOMIC_RELAXED), __atomic_load_n(&g_screenHeight, __ATOMIC_RELAXED),
                                             &generatedVideoModsCount, 1);
    sdlVideo.resolutionIndex = GetDefaultScreenResolutionIndex();

#endif

	Game_loadConfig(NULL);
#ifdef ANDROID
    if (__atomic_load_n(&g_recalculateScreenResolutions, __ATOMIC_RELAXED)){
        sdlVideo.resolutionIndex = GetDefaultScreenResolutionIndex();
    }
#endif

	SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
#ifdef ANDROID
    SDL_SetHint(SDL_HINT_TV_REMOTE_AS_JOYSTICK, "0");
    SDL_SetHint(SDL_HINT_ACCELEROMETER_AS_JOYSTICK, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT_CORRELATE_XINPUT, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_STEAMDECK, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_WII, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_COMBINE_JOY_CONS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_JOY_CONS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_STEAM, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_GAMECUBE, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
#endif

    if (SDL_Init(SDL_INIT_EVERYTHING) < 0) {
        DoomRPG_Error("Could not initialize SDL: %s", SDL_GetError());
    }

#ifndef ANDROID
    flags = SDL_WINDOW_OPENGL| SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    video_w = sdlVideoModes[sdlVideo.resolutionIndex].width;
    video_h = sdlVideoModes[sdlVideo.resolutionIndex].height;
#else
    flags = SDL_WINDOW_OPENGL| SDL_WINDOW_SHOWN;
#endif

    SDL_SetRelativeMouseMode(SDL_TRUE);
	SDL_ShowCursor(SDL_DISABLE);

#ifdef ANDROID
    flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
#else
	if (sdlVideo.fullScreen) {
		flags |= SDL_WINDOW_FULLSCREEN;
	}
#endif

	// Set the highdpi flags - this makes a big difference on Macs with
	// retina displays, especially when using small window sizes.
	flags |= SDL_WINDOW_ALLOW_HIGHDPI;

#ifdef ANDROID
    sdlVideo.fullScreen = true;

    // A window without depth and stencil buffers: SDL_Renderer draws with neither, and a tile GPU writes them out to
    // memory every frame its work is flushed before the swap (Swappy's fence does). Android picks the window's EGL
    // config when it makes the window.
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    SDL_DisplayMode displayMode;
    SDL_GetDesktopDisplayMode(0, &displayMode);

    sdlVideo.window = SDL_CreateWindow("DoomRPG", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, displayMode.w, displayMode.h, flags);

    if (!sdlVideo.window) {
		DoomRPG_Error("Could not set %dx%d video mode: %s", displayMode.w, displayMode.h, SDL_GetError());
    }

    const char *pathToSDLControllerDB = __atomic_load_n(&g_pathToSDLControllerDB, __ATOMIC_ACQUIRE);  // (set on the java side's thread)
    if (!pathToSDLControllerDB || SDL_GameControllerAddMappingsFromFile(pathToSDLControllerDB) < 0) {
        SDL_Log("Couldn't load mappings: %s\n", SDL_GetError());
    } else{
        SDL_Log("Custom controller db was loaded from: %s", pathToSDLControllerDB);
    }
#else
    sdlVideo.window = SDL_CreateWindow("DoomRPG", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, video_w, video_h, flags);

    if (!sdlVideo.window) {
		DoomRPG_Error("Could not set %dx%d video mode: %s", video_w, video_h, SDL_GetError());
    }
#endif

	//SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
	//SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
	//SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");

#if ANDROID
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    // SDL_Renderer's command batching. SDL2 turns it off once a render driver is named, and sdl2-compat follows: it
    // flushed after every draw, each a draw call of its own with its vertices uploaded into one of 8 rotating buffers,
    // which the frame's render pass still reads on a tile GPU. The game makes no GL calls of its own.
    SDL_SetHint(SDL_HINT_RENDER_BATCHING, "1");
#endif
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
#ifdef ANDROID
	SDL_SetHint(SDL_HINT_RENDER_VSYNC, "1");	// (the swap interval stays 1: the app's frame pacing (Swappy) sets the rate)
#else
	SDL_SetHint(SDL_HINT_RENDER_VSYNC, sdlVideo.vSync ? "1" : "0");
#endif

	sdlVideo.renderer = SDL_CreateRenderer(sdlVideo.window, -1, SDL_RENDERER_ACCELERATED);

    sdlVideo.rendererW = sdlVideoModes[sdlVideo.resolutionIndex].width;
    sdlVideo.rendererH = sdlVideoModes[sdlVideo.resolutionIndex].height;

    SDL_SetWindowMinimumSize(sdlVideo.window, sdlVideo.rendererW, sdlVideo.rendererH);
    SDL_RenderSetLogicalSize(sdlVideo.renderer, sdlVideo.rendererW, sdlVideo.rendererH);


#ifdef ANDROID
    SDL_RenderSetIntegerScale(sdlVideo.renderer, SDL_FALSE);
#else
    SDL_RenderSetIntegerScale(sdlVideo.renderer, sdlVideo.integerScaling);
#endif

	// Check for joysticks
	SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");

	sdlController.deadZoneLeft = 25;
	sdlController.deadZoneRight = 25;

	SDL_RescanGamepads();
}


void SDL_Close(void)
{
	printf("SDL_Close\n");
	SDL_CloseGamepads();

	if (sdlVideo.window) {
		SDL_SetWindowFullscreen(sdlVideo.window, 0);
	}

	if (sdlVideo.renderer) {
		SDL_DestroyRenderer(sdlVideo.renderer);
	}

	if (sdlVideo.window) {
		SDL_DestroyWindow(sdlVideo.window);
	}

    //Quit SDL subsystems
    SDL_Quit();
}

SDLVideo_t* SDL_GetVideo(void)
{
	return &sdlVideo;
}

#ifdef ANDROID
int GetDefaultScreenResolutionIndex() {
    if (generatedVideoModsCount <= 0) return 0;

    int index = (int)(generatedVideoModsCount * 0.6);

    if (index >= generatedVideoModsCount) {
        index = generatedVideoModsCount - 1;
    }

    return index;
}
#endif

void SDL_RenderDrawFillCircle(SDL_Renderer* renderer, int x, int y, int r)
{
	int dx, dy, accum;

	dx = r;
	dy = 0;
	accum = dx - (dy << 1) - 1;

	while (dy <= dx) {

		SDL_RenderDrawLine(renderer, dx + x, dy + y, -dx + x, dy + y);
		SDL_RenderDrawLine(renderer, dy + x, dx + y, -dy + x, dx + y);
		SDL_RenderDrawLine(renderer, -dx + x, -dy + y, dx + x, -dy + y);
		SDL_RenderDrawLine(renderer, -dy + x, -dx + y, dy + x, -dx + y);

		dy++;
		if ((accum -= (dy << 1) - 1) < 0) {
			dx--;
			accum += dx << 1;
		}
	}
}

void SDL_RenderDrawCircle(SDL_Renderer* renderer, int x, int y, int r)
{
	int dx, dy, accum;

	dx = r;
	dy = 0;
	accum = dx - (dy << 1) - 1;

	while (dy <= dx) {

		const SDL_Point points[8] = {
			{ dx + x,  dy + y},
			{-dx + x,  dy + y},
			{ dy + x,  dx + y},
			{-dy + x,  dx + y},
			{-dx + x, -dy + y},
			{ dx + x, -dy + y},
			{-dy + x, -dx + y},
			{ dy + x, -dx + y}
		};

		SDL_RenderDrawPoints(renderer, points, 8);

		dy++;
		if ((accum -= (dy << 1) - 1) < 0) {
			dx--;
			accum += dx << 1;
		}
	}
}


//---------------
// The music. fluidsynth renders it into SDL_mixer's stream (Mix_HookMusic), on the thread that mixes the sound effects.
// It had an audio driver of its own: a second output stream (on Android another Oboe stream, which resampled it from
// 44.1 kHz) that rendered the synth, its reverb and its chorus all game long, silence included, and on in the
// background. Now the synth renders only while a player plays, a voice sounds, or the effects' tail after them rings;
// otherwise the hook leaves the mixer's silence, and nothing of the synth runs.
#define MUSIC_TAIL_SECONDS 5

static fluid_player_t* musicPlayers[4];
static int musicPlayerCount;
static int musicFrequency;
static int musicTailFrames;	// (the mixer's thread only)
static bool musicHooked;

static void SDLCALL SDL_MusicHook(void* udata, Uint8* stream, int len)
{
	const int frames = len / (int)(2 * sizeof(Sint16));
	// A stopped player's notes are cut by its callback, inside the next render: they count as voices until then
	bool sounding = fluid_synth_get_active_voice_count(fluidSynth.synth) > 0;
	(void)udata;

	for (int i = 0; i < musicPlayerCount && !sounding; i++) {
		sounding = fluid_player_get_status(musicPlayers[i]) == FLUID_PLAYER_PLAYING;
	}
	if (sounding) {
		musicTailFrames = musicFrequency * MUSIC_TAIL_SECONDS;
	}
	else if (musicTailFrames <= 0) {
		return;
	}
	else {
		musicTailFrames -= frames;
	}

	// The stream holds the mixer's silence, and the sound effects are mixed over this afterwards
	fluid_synth_write_s16(fluidSynth.synth, frames, stream, 0, 2, stream, 1, 2);
}

void SDL_SetMusicPlayers(fluid_player_t* const* players, int count)
{
	// Swapped with the hook out: Mix_HookMusic takes the mixer's lock, so its thread never looks at a deleted player
	if (musicHooked) {
		Mix_HookMusic(NULL, NULL);
	}
	musicPlayerCount = 0;
	for (int i = 0; i < count && musicPlayerCount < (int)SDL_arraysize(musicPlayers); i++) {
		if (players[i] != NULL) {
			musicPlayers[musicPlayerCount++] = players[i];
		}
	}
	if (musicHooked) {
		Mix_HookMusic(SDL_MusicHook, NULL);
	}
}

void SDL_InitAudio(void)
{
	int frequency = 0, channels = 0;
	Uint16 format = 0;
	bool hookMusic;

	printf("SDL_InitAudio\n");

	fluidSynth.settings = NULL;
	fluidSynth.synth = NULL;
	fluidSynth.adriver = NULL;

	// The mixer first: the synth renders at the rate its stream got
	if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 2048) < 0) {
		DoomRPG_Error("Could not initialize SDL Mixer: %s", Mix_GetError());
	}
	Mix_QuerySpec(&frequency, &format, &channels);
	hookMusic = (channels == 2) && (format == AUDIO_S16SYS) && (frequency >= 8000) && (frequency <= 96000);

	// create the settings
	fluidSynth.settings = new_fluid_settings();
	if (fluidSynth.settings == NULL) {
		DoomRPG_Error("Failed to create the settings");
	}
	if (hookMusic) {
		fluid_settings_setnum(fluidSynth.settings, "synth.sample-rate", (double)frequency);
	}

	// create the synthesizer
	fluidSynth.synth = new_fluid_synth(fluidSynth.settings);
	if (fluidSynth.synth == NULL) {
		DoomRPG_Error("Failed to create the synthesizer");
	}

	if (fluid_is_soundfont("gm.sf2")) {
		fluid_synth_sfload(fluidSynth.synth, "gm.sf2", 1);
	}
	else {
		DoomRPG_Error("Cannot find the soundfont %s file", "gm.sf2");
	}

	if (hookMusic) {
		musicFrequency = frequency;
		musicTailFrames = 0;
		musicHooked = true;
		Mix_HookMusic(SDL_MusicHook, NULL);
		return;
	}

	// A stream the synth cannot write into (not 16 bit stereo): its own audio driver, as before
	SDL_Log("SDL_mixer opened %d Hz, %d channels, format 0x%x: the music gets an audio driver of its own", frequency, channels, format);
#ifdef ANDROID
	// The driver by name: the default is the first one fluidsynth was built with, and a build
	// that found OSS headers in the NDK put OSS (/dev/dsp, not on Android) before Oboe.
	if (fluid_settings_setstr(fluidSynth.settings, "audio.driver", "oboe") != FLUID_OK) {
		SDL_Log("fluidsynth has no oboe audio driver, using its default");
	}
#endif

	// create the audio driver
	fluidSynth.adriver = new_fluid_audio_driver(fluidSynth.settings, fluidSynth.synth);
	if (fluidSynth.adriver == NULL) {
		// it checked the synth before and never fired: the game went on silently without music.
		// Still not fatal, the sound effects play through SDL_mixer
		SDL_Log("Failed to create the fluidsynth audio driver, no music");
	}
}

void SDL_CloseAudio(void) {

	// The mixer's thread stops calling into the synth before it goes
	if (musicHooked) {
		Mix_HookMusic(NULL, NULL);
		musicHooked = false;
	}
	musicPlayerCount = 0;

	delete_fluid_audio_driver(fluidSynth.adriver);
	delete_fluid_synth(fluidSynth.synth);
	delete_fluid_settings(fluidSynth.settings);
	// (a pause or a resume may still come, while the window goes)
	fluidSynth.adriver = NULL;
	fluidSynth.synth = NULL;
	fluidSynth.settings = NULL;

	// Left open, the mixer's thread played on into the stream while SDL_Quit took it apart
	Mix_CloseAudio();
	Mix_Quit();
}

//--------------------

// The stick as a d-pad: one direction at a time, the one it is pushed to the most, from the menu's dead zone on. A direction holds on
// until the stick is well out of it: on the edge of the dead zone and on a diagonal it would come again and again, a turn each time.
// 'up' is the first of the four, in the order of the buttons' enum: up, down, left, right
static void ReadStick(float x, float y, int deadZone, int up, boolean* down)
{
	const float push[4] = { -y, y, -x, x };
	const float length = SDL_sqrtf(x * x + y * y);
	const float press = SDL_clamp((float)deadZone / 100.0f, 0.1f, 0.95f);
	int held = -1, most = 0;

	for (int i = 0; i < 4; ++i) {
		if (down[up + i]) {
			held = i;
		}
		down[up + i] = false;
		if (push[i] > push[most]) {
			most = i;
		}
	}
	if (held >= 0 && length >= press * 0.75f && push[held] >= push[most] * 0.7f) {
		down[up + held] = true;
	}
	else if (length >= press) {
		down[up + most] = true;
	}
}

// Of the sticks of all the pads the one pushed the furthest counts, whole
static void Furthest(float* x, float* y, int padX, int padY)
{
	const float fx = (float)padX / 32767.0f, fy = (float)padY / 32767.0f;
	if (fx * fx + fy * fy > *x * *x + *y * *y) {
		*x = fx;
		*y = fy;
	}
}

static int JoystickAxis(SDL_Joystick* joystick, int axis)
{
	return axis < SDL_JoystickNumAxes(joystick) ? SDL_JoystickGetAxis(joystick, axis) : 0;
}

// The button held on the gamepads, all of them as one: of several the first of this order
int SDL_GamepadGetButtonID(void)
{
	static const struct { int button, id; } controllerButtons[] = {
		{ SDL_CONTROLLER_BUTTON_A, CONTROLLER_BUTTON_A },
		{ SDL_CONTROLLER_BUTTON_B, CONTROLLER_BUTTON_B },
		{ SDL_CONTROLLER_BUTTON_X, CONTROLLER_BUTTON_X },
		{ SDL_CONTROLLER_BUTTON_Y, CONTROLLER_BUTTON_Y },
		{ SDL_CONTROLLER_BUTTON_BACK, CONTROLLER_BUTTON_BACK },
		{ SDL_CONTROLLER_BUTTON_START, CONTROLLER_BUTTON_START },
		{ SDL_CONTROLLER_BUTTON_LEFTSTICK, CONTROLLER_BUTTON_LEFT_STICK },
		{ SDL_CONTROLLER_BUTTON_RIGHTSTICK, CONTROLLER_BUTTON_RIGHT_STICK },
		{ SDL_CONTROLLER_BUTTON_LEFTSHOULDER, CONTROLLER_BUTTON_LEFT_BUMPER },
		{ SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, CONTROLLER_BUTTON_RIGHT_BUMPER },
		{ SDL_CONTROLLER_BUTTON_DPAD_UP, CONTROLLER_BUTTON_DPAD_UP },
		{ SDL_CONTROLLER_BUTTON_DPAD_DOWN, CONTROLLER_BUTTON_DPAD_DOWN },
		{ SDL_CONTROLLER_BUTTON_DPAD_LEFT, CONTROLLER_BUTTON_DPAD_LEFT },
		{ SDL_CONTROLLER_BUTTON_DPAD_RIGHT, CONTROLLER_BUTTON_DPAD_RIGHT }
	};
	// a raw joystick's, in the usual order
	static const int joystickButtons[] = {
		CONTROLLER_BUTTON_A, CONTROLLER_BUTTON_B, CONTROLLER_BUTTON_X, CONTROLLER_BUTTON_Y,
		CONTROLLER_BUTTON_LEFT_BUMPER, CONTROLLER_BUTTON_RIGHT_BUMPER, CONTROLLER_BUTTON_BACK, CONTROLLER_BUTTON_START,
		CONTROLLER_BUTTON_LEFT_STICK, CONTROLLER_BUTTON_RIGHT_STICK
	};
	static boolean down[CONTROLLER_BUTTON_MAX];	// (the sticks' directions and the triggers of the last call: they hold on)
	float leftX = 0, leftY = 0, rightX = 0, rightY = 0;
	int leftTrigger = 0, rightTrigger = 0, i, j;

	for (i = CONTROLLER_BUTTON_A; i <= CONTROLLER_BUTTON_DPAD_RIGHT; ++i) {
		down[i] = false;
	}
	for (i = 0; i < MAX_PADS; ++i) {
		const SDLPad_t* pad = &sdlController.pads[i];
		if (pad->controller) {
			for (j = 0; j < (int)SDL_arraysize(controllerButtons); ++j) {
				if (SDL_GameControllerGetButton(pad->controller, (SDL_GameControllerButton)controllerButtons[j].button)) {
					down[controllerButtons[j].id] = true;
				}
			}
			Furthest(&leftX, &leftY, SDL_GameControllerGetAxis(pad->controller, SDL_CONTROLLER_AXIS_LEFTX), SDL_GameControllerGetAxis(pad->controller, SDL_CONTROLLER_AXIS_LEFTY));
			Furthest(&rightX, &rightY, SDL_GameControllerGetAxis(pad->controller, SDL_CONTROLLER_AXIS_RIGHTX), SDL_GameControllerGetAxis(pad->controller, SDL_CONTROLLER_AXIS_RIGHTY));
			leftTrigger = SDL_max(leftTrigger, SDL_GameControllerGetAxis(pad->controller, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
			rightTrigger = SDL_max(rightTrigger, SDL_GameControllerGetAxis(pad->controller, SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
		}
		else if (pad->joystick) {
			const Uint8 hat = SDL_JoystickNumHats(pad->joystick) > 0 ? SDL_JoystickGetHat(pad->joystick, 0) : SDL_HAT_CENTERED;
			for (j = 0; j < (int)SDL_arraysize(joystickButtons) && j < SDL_JoystickNumButtons(pad->joystick); ++j) {
				if (SDL_JoystickGetButton(pad->joystick, j)) {
					down[joystickButtons[j]] = true;
				}
			}
			if (hat & SDL_HAT_UP) down[CONTROLLER_BUTTON_DPAD_UP] = true;
			if (hat & SDL_HAT_DOWN) down[CONTROLLER_BUTTON_DPAD_DOWN] = true;
			if (hat & SDL_HAT_LEFT) down[CONTROLLER_BUTTON_DPAD_LEFT] = true;
			if (hat & SDL_HAT_RIGHT) down[CONTROLLER_BUTTON_DPAD_RIGHT] = true;
			Furthest(&leftX, &leftY, JoystickAxis(pad->joystick, 0), JoystickAxis(pad->joystick, 1));
			Furthest(&rightX, &rightY, JoystickAxis(pad->joystick, 3), JoystickAxis(pad->joystick, 2));
		}
	}
	ReadStick(leftX, leftY, sdlController.deadZoneLeft, CONTROLLER_BUTTON_LAXIS_UP, down);
	ReadStick(rightX, rightY, sdlController.deadZoneRight, CONTROLLER_BUTTON_RAXIS_UP, down);
	// a trigger was held as soon as it was not exactly at rest, and the sticks did nothing meanwhile
	down[CONTROLLER_BUTTON_LEFT_TRIGGER] = leftTrigger >= (down[CONTROLLER_BUTTON_LEFT_TRIGGER] ? 11469 : 16384);
	down[CONTROLLER_BUTTON_RIGHT_TRIGGER] = rightTrigger >= (down[CONTROLLER_BUTTON_RIGHT_TRIGGER] ? 11469 : 16384);

	for (i = CONTROLLER_BUTTON_A; i <= CONTROLLER_BUTTON_DPAD_RIGHT; ++i) {
		if (down[i]) {
			return i;
		}
	}
	if (down[CONTROLLER_BUTTON_LEFT_TRIGGER]) {
		return CONTROLLER_BUTTON_LEFT_TRIGGER;
	}
	if (down[CONTROLLER_BUTTON_RIGHT_TRIGGER]) {
		return CONTROLLER_BUTTON_RIGHT_TRIGGER;
	}
	for (i = CONTROLLER_BUTTON_LAXIS_UP; i <= CONTROLLER_BUTTON_RAXIS_RIGHT; ++i) {
		if (down[i]) {
			return i;
		}
	}
	return CONTROLLER_BUTTON_INVALID;
}

char buttonNames[][16] = {
        "Gamepad A",
        "Gamepad B",
        "Gamepad X",
        "Gamepad Y",
        "Back",
        "Start",
        "Left Stick",
        "Right Stick",
        "Left Bumper",
        "Right Bumper",
        "D-Pad Up",
        "D-Pad Down",
        "D-Pad Left",
        "D-Pad Right",
        "L-Stick Up",
        "L-Stick Down",
        "L-Stick Left",
        "L-Stick Right",
        "R-Stick Up",
        "R-Stick Down",
        "R-Stick Left",
        "R-Stick Right",
        "Left Trigger",
        "Right Trigger"
};

char *SDL_GameControllerGetNameButton(int id) {

	if (id > CONTROLLER_BUTTON_INVALID && id < CONTROLLER_BUTTON_MAX) {	// (from the config file)
		return buttonNames[id];
	}

	return "";
}

char mouseButtonNames[][20] = {
	"Mouse Left",
	"Mouse Middle",
	"Mouse Right",
	"Mouse X1",
	"Mouse X2",
	"Mouse Wheel Up",
	"Mouse Wheel Down",
	"Mouse Motion Up",
	"Mouse Motion Down",
	"Mouse Motion Left",
	"Mouse Motion Right"
};

char* SDL_MouseGetNameButton(int id)
{
	if (id != MOUSE_BUTTON_INVALID) {
		return mouseButtonNames[id];
	}

	return "";
}

