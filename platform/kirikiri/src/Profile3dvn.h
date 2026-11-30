// 3DVN: the engine's log switch and a light frame profiler (src/3dvn/Profile3dvn.cpp).
//
// Both are off unless asked for: KRKR_LOG=1 / KRKR_PROF=1 in the environment (the Android app
// sets them from the -krkrlog / -krkrprof options, see platform/kirikiri/README.md), or the
// options -krkrlog=yes / -krkrprof=yes (or =SECONDS) on the command line.
//
// The profiler splits the main loop's time into phases. A scope's time is its own: a phase
// opened inside another (a transition inside layer composition) is taken out of the outer one.
#ifndef PROFILE3DVN_H
#define PROFILE3DVN_H

#include "tjsTypes.h"

enum
{
	TVP3DVN_PROF_EVENTS,    // SDL events, timers, TJS / KAG script (whatever is not below)
	TVP3DVN_PROF_COMPOSE,   // layer composition (LayerManager -> draw device)
	TVP3DVN_PROF_TRANS,     // transition handlers (crossfade, universal, extrans ...)
	TVP3DVN_PROF_UPLOAD,    // the picture into the texture (SDL_UpdateTexture)
	TVP3DVN_PROF_PRESENT,   // drawing to the screen, hi-res text included
	TVP3DVN_PROF_IMAGE,     // image loading and decoding (cache misses)
	TVP3DVN_PROF_SOUND,     // sound decoding
	TVP3DVN_PROF_MOVIE,     // movie decoding (pl_mpeg)
	TVP3DVN_PROF_TEXT,      // Layer.drawText (glyphs into the layer, hi-res text's record)
	TVP3DVN_PROF_N
};

extern bool TVP3dvnProfOn;          // the profiler is on (read this before calling the rest)
bool TVP3dvnLogOn();                // the engine's console log is printed
void TVP3dvnProfEnter(int phase);
void TVP3dvnProfLeave();
void TVP3dvnProfFrameBegin();       // start / end of one main loop pass (Application::Run)
void TVP3dvnProfFrameEnd();
void TVP3dvnProfPresented();        // one picture put on the screen
void TVP3dvnProfImage(const tjs_char *name, double ms);   // an image was loaded from storage
void TVP3dvnProfHires(int phase, double ms);  // HiresText3dvn.cpp's own phases, for the line
double TVP3dvnProfNow();            // ms, monotonic

struct TVP3dvnProfScope
{
	bool Active;
	explicit TVP3dvnProfScope(int phase) : Active(TVP3dvnProfOn) { if (Active) TVP3dvnProfEnter(phase); }
	~TVP3dvnProfScope() { if (Active) TVP3dvnProfLeave(); }
};

// an image load: its phase, and its name and time for the slow frame lines
struct TVP3dvnProfImageScope : TVP3dvnProfScope
{
	const tjs_char *Name;
	double Start;
	explicit TVP3dvnProfImageScope(const tjs_char *name)
		: TVP3dvnProfScope(TVP3DVN_PROF_IMAGE), Name(name), Start(Active ? TVP3dvnProfNow() : 0) {}
	~TVP3dvnProfImageScope() { if (Active) TVP3dvnProfImage(Name, TVP3dvnProfNow() - Start); }
};

#endif
