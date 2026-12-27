#ifndef SDL_VIDEO_H__
#define SDL_VIDEO_H__

typedef struct SDLVideo_s
{
	SDL_Window* window;
	SDL_Renderer* renderer;
	int rendererW;
	int rendererH;
	boolean fullScreen;
	boolean vSync;
	boolean integerScaling;
	boolean displaySoftKeys;
	int resolutionIndex;
} SDLVideo_t;

extern SDLVideo_t sdlVideo;

void SDL_InitVideo(void);
void SDL_Close(void);
SDLVideo_t* SDL_GetVideo(void);
void SDL_RenderDrawFillCircle(SDL_Renderer* renderer, int x, int y, int r);
void SDL_RenderDrawCircle(SDL_Renderer* renderer, int x, int y, int r);

//-----

#include <fluidsynth.h>
typedef struct FluidSynth_s
{
	fluid_settings_t* settings;
	fluid_synth_t* synth;
	fluid_audio_driver_t* adriver;
} FluidSynth_t;

extern FluidSynth_t fluidSynth;

void SDL_InitAudio(void);
void SDL_CloseAudio(void);
// The music players the mixer's music hook asks whether they play; NULL, 0 before they are deleted
void SDL_SetMusicPlayers(fluid_player_t* const* players, int count);
void SDL_RescanGamepads(void);
void SDL_CloseGamepads(void);
boolean SDL_HasGamepad(void);
void SDL_RumbleGamepads(int ms);
//-----
#define MAX_PADS 8

typedef struct SDLPad_s
{
	SDL_GameController* controller;	// NULL: a raw joystick
	SDL_Joystick* joystick;	// the controller's own, or the raw one; NULL: a free place
	SDL_Haptic* haptic;
	SDL_JoystickID id;
} SDLPad_t;

typedef struct SDLController_s
{
	SDLPad_t pads[MAX_PADS];
	int deadZoneLeft;
	int deadZoneRight;
} SDLController_t;

extern SDLController_t sdlController;

typedef struct SDLVidModes_s
{
	int width, height;
} SDLVidModes_t;

#ifdef ANDROID
extern SDLVidModes_t *sdlVideoModes;
extern int generatedVideoModsCount;
extern int GetDefaultScreenResolutionIndex();
#else
extern SDLVidModes_t sdlVideoModes[14];
#endif

int SDL_GamepadGetButtonID(void);
char* SDL_GameControllerGetNameButton(int id);

char* SDL_MouseGetNameButton(int id);

#endif
