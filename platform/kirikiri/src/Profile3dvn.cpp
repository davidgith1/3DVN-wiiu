// 3DVN: the engine's log switch and a light frame profiler (see Profile3dvn.h).
//
// KRKR_PROF=1 (or -krkrprof=yes; KRKR_PROF=N / -krkrprof=N: every N seconds, default 5) logs
// one line per period:
//
//   (3DVN) prof: t=35s fps=29.9 presents=150 loops=812 work/frame=8.1 maxpass=31.0 busy=24% cpu=41% main=26%
//     | ms/s: events=91.2 text=20.1 compose=60.3 trans=12.0 upload=20.1 present=40.5 image=8.0(3) sound=0.0+bg9.1
//     movie=0.0+bg0.0 bgimage=0.0(0) | hires ms/s: compose=.. mask=.. uploadG=.. overlay=.. uploadOv=.. | at g01.ks:120 *p12
//
// fps = pictures put on the screen per second; loops = main loop passes (KiriKiri runs them
// back to back while a continuous handler or animation is active, else it waits for events);
// work/frame = the main loop's busy time per picture, maxpass = the longest single pass (a
// hitch); busy = the main thread's busy share of the wall time (not waiting for events);
// cpu = the whole process's CPU time per wall time (all threads: 100% = one core), main = the
// main thread's. The phases are ms per second of wall
// time (each phase's own time: a transition inside composition counts as trans), so 1000 is a
// whole core; "+bg" is the same work on other threads (sound decoding, async image loads).
// image=MS(N): N images loaded (cache misses). "at" is KAG's current scenario, line and label.
// A pass longer than 50 ms (KRKR_PROF_SLOW=MS) gets a line of its own with its phases and the
// images it loaded, and the main thread's CPU time in it (far less: it waited on a lock or the
// disk):   (3DVN) prof slow: 73.2 ms (CPU 70.1) at g01.ks:120 *p12 | events=50.1 compose=20.0 ... | bgimage/x.png 30.2
//
// On Android the lines go to logcat with the tag "krkrprof" (adb logcat -s krkrprof), on the PC
// to stderr.
#include "tjsCommHead.h"
#include "Profile3dvn.h"
#include "ScriptMgnIntf.h"
#include "SysInitIntf.h"
#include "CharacterSet.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <time.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace
{

const char *const PhaseName[TVP3DVN_PROF_N] =
	{ "events", "compose", "trans", "upload", "present", "image", "sound", "movie", "text" };

int EnvLevel(const char *name)   // unset / empty / "0" / "no": 0; "yes": 1; a number: itself
{
	const char *e = getenv(name);
	if (!e || !*e || !strcmp(e, "0") || !strcmp(e, "no")) return 0;
	int v = atoi(e);
	return v > 0 ? v : 1;
}

int OptionLevel(const tjs_char *name)   // the same for a command line option
{
	tTJSVariant v;
	if (!TVPGetCommandLine(name, &v)) return 0;
	ttstr s = v;
	if (s == TJS_W("no") || s == TJS_W("0") || s.IsEmpty()) return 0;
	tjs_int n = 0;
	for (const tjs_char *p = s.c_str(); *p >= '0' && *p <= '9'; p++) n = n * 10 + (*p - '0');
	return n > 0 ? n : 1;
}

double Clock(clockid_t id)
{
	timespec ts;
	clock_gettime(id, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

void Out(const char *line)
{
#ifdef __ANDROID__
	__android_log_write(ANDROID_LOG_INFO, "krkrprof", line);
#else
	fprintf(stderr, "%s\n", line);
#endif
}

std::string Utf8(const ttstr &s)
{
	std::vector<char> buf(s.GetLen() * 4 + 1);
	tjs_int n = TVPWideCharToUtf8String(s.c_str(), buf.data());
	if (n < 0) n = 0;
	return std::string(buf.data(), (size_t)n);
}

// KAG's current place: "storage:line *label" (empty outside KAG)
std::string Where()
{
	try
	{
		tTJSVariant r;
		TVPExecuteExpression(TJS_W("(typeof global.kag != 'undefined' && kag !== void && typeof kag.conductor != 'undefined' && kag.conductor !== void) ? ")
			TJS_W("(kag.conductor.curStorage + ':' + (kag.conductor.curLine + 1) + ' ' + kag.conductor.curLabel) : ''"), &r);
		std::string w = Utf8(ttstr(r));
		while (!w.empty() && w.back() == ' ') w.pop_back();
		return w;
	}
	catch (...)
	{
		return std::string();
	}
}

struct ThreadState
{
	bool main = false;
	int depth = 0;
	int stack[32];
	double last = 0;
};
thread_local ThreadState TS;

bool Inited = false;
int LogLevel = -1;
int Interval = 5;        // seconds
double SlowMs = 50;
// main thread, this pass
double FramePh[TVP3DVN_PROF_N];
double FrameStart = 0, FrameCpu = 0;
std::vector<std::pair<std::string, double>> FrameImages;
// main thread, this period
double Ph[TVP3DVN_PROF_N];
double Hires[8];
double BusySum = 0, BusyMax = 0;
int Loops = 0, Presents = 0, Images = 0;
double PeriodStart = 0, Cpu0 = 0, MainCpu0 = 0, Start = 0;
// other threads
std::atomic<long long> BgNs[TVP3DVN_PROF_N];
std::atomic<int> BgImages(0);

void Add(int phase, double ms)
{
	if (TS.main) FramePh[phase] += ms;
	else BgNs[phase] += (long long)(ms * 1e6);
}

struct EnvInit
{
	EnvInit()
	{
		int p = EnvLevel("KRKR_PROF");
		if (p) { TVP3dvnProfOn = true; if (p > 1) Interval = p; }
		Start = TVP3dvnProfNow();
	}
} TheEnvInit;

void Init()
{
	Inited = true;
	int p = OptionLevel(TJS_W("-krkrprof"));
	if (!p) p = EnvLevel("KRKR_PROF");   // again: Android's activity sets it after the library may have loaded
	if (p) { TVP3dvnProfOn = true; if (p > 1) Interval = p; }
	if (OptionLevel(TJS_W("-krkrlog"))) LogLevel = 1;
	int s = EnvLevel("KRKR_PROF_SLOW");
	if (s > 1) SlowMs = s;
	if (!TVP3dvnProfOn) return;
	double now = TVP3dvnProfNow();
	char line[512];
	snprintf(line, sizeof line, "(3DVN) prof: on, every %d s, slow passes > %.0f ms; first main loop pass %.0f ms after the engine "
		"loaded; before it: image=%.1f ms (%d loads), sound=%.1f, other phases %.1f ms (not timed: script)", Interval, SlowMs,
		now - Start, BgNs[TVP3DVN_PROF_IMAGE] / 1e6, BgImages.load(), BgNs[TVP3DVN_PROF_SOUND] / 1e6,
		(BgNs[TVP3DVN_PROF_COMPOSE] + BgNs[TVP3DVN_PROF_TRANS] + BgNs[TVP3DVN_PROF_UPLOAD] + BgNs[TVP3DVN_PROF_PRESENT]) / 1e6);
	Out(line);
	for (auto &v : BgNs) v = 0;
	BgImages = 0;
	PeriodStart = now;
	Cpu0 = Clock(CLOCK_PROCESS_CPUTIME_ID);
	MainCpu0 = Clock(CLOCK_THREAD_CPUTIME_ID);
}

void Report(double now)
{
	double wall = now - PeriodStart;
	if (wall <= 0) return;
	double cpu = Clock(CLOCK_PROCESS_CPUTIME_ID), mcpu = Clock(CLOCK_THREAD_CPUTIME_ID);
	double k = 1000.0 / wall;   // -> ms per second
	double bg[TVP3DVN_PROF_N];
	for (int i = 0; i < TVP3DVN_PROF_N; i++) bg[i] = BgNs[i].exchange(0) / 1e6;
	int bgimages = BgImages.exchange(0);
	std::string at = Where();
	char line[1024];
	snprintf(line, sizeof line,
		"(3DVN) prof: t=%.0fs fps=%.1f presents=%d loops=%d work/frame=%.1f maxpass=%.1f busy=%.0f%% cpu=%.0f%% main=%.0f%% | ms/s: "
		"events=%.1f text=%.1f compose=%.1f trans=%.1f upload=%.1f present=%.1f image=%.1f(%d) sound=%.1f+bg%.1f movie=%.1f+bg%.1f bgimage=%.1f(%d) | "
		"hires ms/s: compose=%.1f mask=%.1f uploadG=%.1f overlay=%.1f uploadOv=%.1f | at %s",
		(now - Start) / 1000, Presents * k, Presents, Loops, Presents ? BusySum / Presents : 0.0, BusyMax, BusySum * 100 / wall,
		(cpu - Cpu0) * 100 / wall, (mcpu - MainCpu0) * 100 / wall,
		Ph[TVP3DVN_PROF_EVENTS] * k, Ph[TVP3DVN_PROF_TEXT] * k, Ph[TVP3DVN_PROF_COMPOSE] * k, Ph[TVP3DVN_PROF_TRANS] * k, Ph[TVP3DVN_PROF_UPLOAD] * k,
		Ph[TVP3DVN_PROF_PRESENT] * k, Ph[TVP3DVN_PROF_IMAGE] * k, Images, Ph[TVP3DVN_PROF_SOUND] * k, bg[TVP3DVN_PROF_SOUND] * k,
		Ph[TVP3DVN_PROF_MOVIE] * k, bg[TVP3DVN_PROF_MOVIE] * k, bg[TVP3DVN_PROF_IMAGE] * k, bgimages,
		Hires[1] * k, Hires[3] * k, Hires[4] * k, Hires[5] * k, Hires[6] * k, at.empty() ? "-" : at.c_str());
	Out(line);
	for (double &v : Ph) v = 0;
	for (double &v : Hires) v = 0;
	BusySum = BusyMax = 0;
	Loops = Presents = Images = 0;
	PeriodStart = now;
	Cpu0 = cpu;
	MainCpu0 = mcpu;
}

} // namespace

bool TVP3dvnProfOn = false;

double TVP3dvnProfNow()
{
	return Clock(CLOCK_MONOTONIC);
}

bool TVP3dvnLogOn()
{
	if (LogLevel < 0) LogLevel = EnvLevel("KRKR_LOG") ? 1 : 0;   // the option is read once the main loop runs
	return LogLevel > 0;
}

void TVP3dvnProfEnter(int phase)
{
	double now = TVP3dvnProfNow();
	ThreadState &t = TS;
	if (t.depth > 0) Add(t.stack[t.depth - 1], now - t.last);
	if (t.depth < 32) t.stack[t.depth] = phase;
	t.depth++;
	t.last = now;
}

void TVP3dvnProfLeave()
{
	double now = TVP3dvnProfNow();
	ThreadState &t = TS;
	if (t.depth <= 0) return;
	t.depth--;
	if (t.depth < 32) Add(t.stack[t.depth], now - t.last);
	t.last = now;
}

void TVP3dvnProfFrameBegin()
{
	if (!Inited) Init();
	if (!TVP3dvnProfOn) return;
	TS.main = true;
	TS.depth = 0;
	FrameStart = TVP3dvnProfNow();
	FrameCpu = Clock(CLOCK_THREAD_CPUTIME_ID);
	TVP3dvnProfEnter(TVP3DVN_PROF_EVENTS);
}

void TVP3dvnProfFrameEnd()
{
	if (!TVP3dvnProfOn || !TS.main) return;
	while (TS.depth > 0) TVP3dvnProfLeave();
	double now = TVP3dvnProfNow();
	double busy = now - FrameStart;
	BusySum += busy;
	if (busy > BusyMax) BusyMax = busy;
	Loops++;
	for (int i = 0; i < TVP3DVN_PROF_N; i++) Ph[i] += FramePh[i];
	if (busy > SlowMs)
	{
		std::string at = Where();
		std::string s;
		char buf[256];
		// its CPU time: much less than the time means the main thread waited (a lock, the disk)
		snprintf(buf, sizeof buf, "(3DVN) prof slow: %.1f ms (CPU %.1f) at %s |", busy,
			Clock(CLOCK_THREAD_CPUTIME_ID) - FrameCpu, at.empty() ? "-" : at.c_str());
		s = buf;
		for (int i = 0; i < TVP3DVN_PROF_N; i++)
			if (FramePh[i] >= 0.05) { snprintf(buf, sizeof buf, " %s=%.1f", PhaseName[i], FramePh[i]); s += buf; }
		if (!FrameImages.empty())
		{
			s += " |";
			size_t n = 0;
			for (auto &im : FrameImages)
			{
				if (++n > 8) { snprintf(buf, sizeof buf, " (+%d)", (int)(FrameImages.size() - 8)); s += buf; break; }
				snprintf(buf, sizeof buf, " %s %.1f", im.first.c_str(), im.second);
				s += buf;
			}
		}
		Out(s.c_str());
	}
	for (double &v : FramePh) v = 0;
	FrameImages.clear();
	if (now - PeriodStart >= Interval * 1000.0) Report(now);
}

void TVP3dvnProfPresented()
{
	if (TS.main) Presents++;
}

void TVP3dvnProfImage(const tjs_char *name, double ms)
{
	if (!TS.main) { BgImages++; return; }
	Images++;
	if (FrameImages.size() >= 64) return;
	std::string n = Utf8(ttstr(name));
	size_t cut = n.find_last_of("/>");   // the file's name, without the game's folder or archive
	FrameImages.emplace_back(cut == std::string::npos ? n : n.substr(cut + 1), ms);
}

void TVP3dvnProfHires(int phase, double ms)
{
	if (phase >= 0 && phase < 8) Hires[phase] += ms;
}
