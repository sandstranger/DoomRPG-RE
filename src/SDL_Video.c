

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

void OpenController(int deviceId){

    if (sdlController.gGameController || sdlController.gJoystick){
        return;
    }

    printf("Joysticks connected: %d\n", SDL_NumJoysticks());

    // Open game controller and check if it supports rumble
    sdlController.gGameController = SDL_GameControllerOpen(deviceId);
    if (sdlController.gGameController) {
        // Check if joystick supports Rumble
       if (!SDL_GameControllerHasRumble(sdlController.gGameController)) {
            printf("Warning: Game controller does not have rumble! SDL Error: %s\n", SDL_GetError());
        }
    }

    // Load joystick if game controller could not be loaded
    if (sdlController.gGameController == NULL) {
        // Open first joystick
        sdlController.gJoystick = SDL_JoystickOpen(deviceId);
        if (sdlController.gJoystick == NULL) {
            printf("Warning: Unable to open joystick! SDL Error: %s\n", SDL_GetError());
        }
        else
        {
            // Check if joystick supports haptic
            if (!SDL_JoystickIsHaptic(sdlController.gJoystick)) {
                printf("Warning: Controller does not support haptics! SDL Error: %s\n", SDL_GetError());
            }
            else
            {
                // Get joystick haptic device
                sdlController.gJoyHaptic = SDL_HapticOpenFromJoystick(sdlController.gJoystick);
                if (sdlController.gJoyHaptic == NULL) {
                    printf("Warning: Unable to get joystick haptics! SDL Error: %s\n", SDL_GetError());
                }
                else
                {
                    // Initialize rumble
                    if (SDL_HapticRumbleInit(sdlController.gJoyHaptic) < 0) {
                        printf("Warning: Unable to initialize haptic rumble! SDL Error: %s\n", SDL_GetError());
                    }
                }
            }
        }
    }
}

void CloseController(){
    if (sdlController.gGameController){
        SDL_GameControllerClose(sdlController.gGameController);
        sdlController.gGameController = NULL;
    }

    if (sdlController.gJoyHaptic){
        SDL_HapticClose(sdlController.gJoyHaptic);
        sdlController.gJoyHaptic = NULL;
    }

    if (sdlController.gJoystick){
        SDL_JoystickClose(sdlController.gJoystick);
        sdlController.gJoystick = NULL;
    }
}


void RescanAndOpenFirstConnectedDevice(){
    SDL_GameControllerUpdate();
    if (sdlController.gGameController && !SDL_GameControllerGetAttached (sdlController.gGameController)){
        CloseController();
    }

    if (sdlController.gJoystick && !SDL_JoystickGetAttached(sdlController.gJoystick)){
        CloseController();
    }

    const int numJoysticks = SDL_NumJoysticks();

    for (int joyIdx = numJoysticks - 1; joyIdx >= 0; --joyIdx) {
        // at first open only game controllers
        if (SDL_IsGameController(joyIdx)) {

            const char* name = SDL_GameControllerNameForIndex(joyIdx);
            if (name && (
                    strstr(name, "remote") ||
                    strstr(name, "AOSP") ||
                    strstr(name, "TV") ||
                    strstr(name, "input"))
                    ) {
                continue; // Пропускаем пульт
            }

            OpenController(joyIdx);

            if (sdlController.gGameController || sdlController.gJoystick){
                return;
            }
        }
    }

    for (int joyIdx = numJoysticks - 1; joyIdx >= 0; --joyIdx) {

        const char* name = SDL_JoystickNameForIndex(joyIdx);
        if (name && (
                strstr(name, "remote") ||
                strstr(name, "AOSP") ||
                strstr(name, "TV") ||
                strstr(name, "input"))
                ) {
            continue; // Пропускаем пульт
        }

        OpenController(joyIdx);

        if (sdlController.gGameController || sdlController.gJoystick){
            return;
        }
    }
}

#if ANDROID
void rescanGameControllersForced(char *targetVirtualControllerGUID){
    RescanAndOpenFirstConnectedDevice();
}
#endif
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

	sdlController.gGameController = NULL;
	sdlController.gJoystick = NULL;
	sdlController.gJoyHaptic = NULL;
	sdlController.deadZoneLeft = 25;
	sdlController.deadZoneRight = 25;

	if (SDL_NumJoysticks() < 1) {
		printf("Warning: No joysticks connected!\n");
	}
	else {
        RescanAndOpenFirstConnectedDevice();
	}
}


void SDL_Close(void)
{
	printf("SDL_Close\n");
	//Close game controller or joystick with haptics
	if (sdlController.gGameController) {
		SDL_GameControllerClose(sdlController.gGameController);
	}

	if (sdlController.gJoyHaptic) {
		SDL_HapticClose(sdlController.gJoyHaptic);
	}

	if (sdlController.gJoystick) {
		SDL_JoystickClose(sdlController.gJoystick);
	}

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

	Mix_Quit();
}

//--------------------

int SDL_GameControllerGetButtonID(void)
{
	int deadZoneLeft, deadZoneRight;

	deadZoneLeft = (sdlController.deadZoneLeft * 32768) / 100;
	deadZoneRight = (sdlController.deadZoneRight * 32768) / 100;

	if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_A)) {
		return CONTROLLER_BUTTON_A;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_B)) {
		return CONTROLLER_BUTTON_B;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_X)) {
		return CONTROLLER_BUTTON_X;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_Y)) {
		return CONTROLLER_BUTTON_Y;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_BACK)) {
		return CONTROLLER_BUTTON_BACK;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_START)) {
		return CONTROLLER_BUTTON_START;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_LEFTSTICK)) {
		return CONTROLLER_BUTTON_LEFT_STICK;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) {
		return CONTROLLER_BUTTON_RIGHT_STICK;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) {
		return CONTROLLER_BUTTON_LEFT_BUMPER;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) {
		return CONTROLLER_BUTTON_RIGHT_BUMPER;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_DPAD_UP)) {
		return CONTROLLER_BUTTON_DPAD_UP;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) {
		return CONTROLLER_BUTTON_DPAD_DOWN;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) {
		return CONTROLLER_BUTTON_DPAD_LEFT;
	}
	else if (SDL_GameControllerGetButton(sdlController.gGameController, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) {
		return CONTROLLER_BUTTON_DPAD_RIGHT;
	}
	else if (SDL_GameControllerGetAxis(sdlController.gGameController, SDL_CONTROLLER_AXIS_TRIGGERLEFT)) {
		return CONTROLLER_BUTTON_LEFT_TRIGGER;
	}
	else if (SDL_GameControllerGetAxis(sdlController.gGameController, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
		return CONTROLLER_BUTTON_RIGHT_TRIGGER;
	}
	else {

		// Y axis motion
		int16_t yVal = SDL_GameControllerGetAxis(sdlController.gGameController, SDL_CONTROLLER_AXIS_LEFTY);
		// Below of dead zone
		if (yVal < -deadZoneLeft) {
			return CONTROLLER_BUTTON_LAXIS_UP;
		}
		// Above of dead zone
		else if (yVal > deadZoneLeft) {
			return CONTROLLER_BUTTON_LAXIS_DOWN;
		}

		// X axis motion
		int16_t xVal = SDL_GameControllerGetAxis(sdlController.gGameController, SDL_CONTROLLER_AXIS_LEFTX);
		// Left of dead zone
		if (xVal < -deadZoneLeft) {
			return CONTROLLER_BUTTON_LAXIS_LEFT;
		}
		// Right of dead zone
		else if (xVal > deadZoneLeft) {
			return CONTROLLER_BUTTON_LAXIS_RIGHT;
		}


		// Y axis motion
		yVal = SDL_GameControllerGetAxis(sdlController.gGameController, SDL_CONTROLLER_AXIS_RIGHTY);
		// Below of dead zone
		if (yVal < -deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_UP;
		}
		// Above of dead zone
		else if (yVal > deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_DOWN;
		}

		// X axis motion
		xVal = SDL_GameControllerGetAxis(sdlController.gGameController, SDL_CONTROLLER_AXIS_RIGHTX);
		// Left of dead zone
		if (xVal < -deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_LEFT;
		}
		// Right of dead zone
		else if (xVal > deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_RIGHT;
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

	if (id != CONTROLLER_BUTTON_INVALID) {
		return buttonNames[id];
	}

	return "";
}

int SDL_JoystickGetButtonID(void)
{
	int numAxes, deadZoneLeft, deadZoneRight;

	deadZoneLeft = (sdlController.deadZoneLeft * 32768) / 100;
	deadZoneRight = (sdlController.deadZoneRight * 32768) / 100;

	if (SDL_JoystickGetButton(sdlController.gJoystick, 0)) {
		return CONTROLLER_BUTTON_A;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 1)) {
		return CONTROLLER_BUTTON_B;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 2)) {
		return CONTROLLER_BUTTON_X;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 3)) {
		return CONTROLLER_BUTTON_Y;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 4)) {
		return SDL_CONTROLLER_BUTTON_LEFTSHOULDER;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 5)) {
		return SDL_CONTROLLER_BUTTON_RIGHTSHOULDER;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 6)) {
		return CONTROLLER_BUTTON_BACK;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 7)) {
		return CONTROLLER_BUTTON_START;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 8)) {
		return SDL_CONTROLLER_BUTTON_LEFTSTICK;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 9)) {
		return SDL_CONTROLLER_BUTTON_RIGHTSTICK;
	}
	else if (SDL_JoystickGetButton(sdlController.gJoystick, 10)) {
		return SDL_CONTROLLER_BUTTON_GUIDE;
	}
	else {
		numAxes = SDL_JoystickNumAxes(sdlController.gJoystick);

		// Y axis motion
		int16_t yVal = SDL_JoystickGetAxis(sdlController.gJoystick, 1);
		// Below of dead zone
		if (yVal < -deadZoneLeft) {
            return CONTROLLER_BUTTON_DPAD_UP;
		}
		// Above of dead zone
		else if (yVal > deadZoneLeft) {
            return CONTROLLER_BUTTON_DPAD_DOWN;
		}

		// X axis motion
		int16_t xVal = SDL_JoystickGetAxis(sdlController.gJoystick, 0);
		// Left of dead zone
		if (xVal < -deadZoneLeft) {
            return CONTROLLER_BUTTON_DPAD_LEFT;
		}
		// Right of dead zone
		else if (xVal > deadZoneLeft) {
            return CONTROLLER_BUTTON_DPAD_RIGHT;
		}

		// Y axis motion
		yVal = SDL_JoystickGetAxis(sdlController.gJoystick, 2);
		// Below of dead zone
		if (yVal < -deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_UP;
		}
		// Above of dead zone
		else if (yVal > deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_DOWN;
		}

		// X axis motion
		xVal = SDL_JoystickGetAxis(sdlController.gJoystick, 3);
		// Left of dead zone
		if (xVal < -deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_LEFT;
		}
		// Right of dead zone
		else if (xVal > deadZoneRight) {
			return CONTROLLER_BUTTON_RAXIS_RIGHT;
		}
	}
	
	return CONTROLLER_BUTTON_INVALID;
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

