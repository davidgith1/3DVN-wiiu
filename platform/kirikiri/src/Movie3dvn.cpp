// 3DVN: movies for KiriKiri games (krmovie.dll on Windows): the VideoOverlay class, built on
// pl_mpeg (MIT; MPEG-1 video + MP2 audio in an MPEG program stream, the .mpg files KiriKiri 2
// games ship, e.g. G-Senjou no Maou's video/op_movie.mpg). It replaces Kirikiri SDL2's
// src/core/visual/sdl2/VideoOvlImpl.cpp, whose methods do nothing outside Windows (the class and
// its header, VideoOvlImpl.h, stay as they are).
//
//   layer mode (vomLayer)   each frame is drawn into the game's layer(s) (videolayer channel
//                           1 / 2), as krmovie does; KAG's [video mode=layer] / [videolayer]
//   overlay / mixer modes   the frame is drawn into a layer of our own over the whole picture,
//                           at the overlay's rectangle (on Windows: a video window on top)
//
// Video is decoded on a thread of its own, a few pictures ahead (Y, Cb, Cr planes); the main
// thread, against a clock (continuous event hook), takes the picture due and converts it straight
// into the layer's pixels (src/Yuv3dvn.h: pl_mpeg's colours, NEON on ARM); pictures that are late
// are dropped without being converted. The sound goes through an ordinary WaveSoundBuffer whose
// decoder (registered here) reads the same file's MP2 stream on the sound thread, so it follows
// the engine's sound device and volume.
// Events as krmovie sends them: onStatusChanged ("play", "stop" at the end, ...), onPeriod
// (prepare, loop, segment loop, period frame), onFrameUpdate.
//
// Test aid: -3dvn-test-eval=EXPR evaluates a TJS expression -3dvn-test-evaldelay=MS (default
// 10000) after the game made its first VideoOverlay, e.g.
// -3dvn-test-eval=kag.process('title.ks','*extra_movie')  (G-Senjou's movie test label)

#include "tjsCommHead.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
#include "MsgIntf.h"
#include "VideoOvlImpl.h"
#include "Profile3dvn.h"
#include "DebugIntf.h"
#include "LayerIntf.h"
#include "LayerBitmapIntf.h"
#include "SysInitIntf.h"
#include "StorageIntf.h"
#include "EventIntf.h"
#include "WaveIntf.h"
#include "ScriptMgnIntf.h"
#include "WindowIntf.h"
#include "TickCount.h"

#define PL_MPEG_IMPLEMENTATION
#define PLM_NO_STDIO
#include "pl_mpeg.h"
#include "Yuv3dvn.h"

//---------------------------------------------------------------------------
// pl_mpeg reading from a KiriKiri storage (archives included)
//---------------------------------------------------------------------------
//---------------------------------------------------------------------------
// timings for the profiler (-krkrprof): one line per movie when it ends or is closed
//---------------------------------------------------------------------------
struct tTVP3dvnMovieStat
{
	double Sum = 0, Max = 0;
	int Count = 0;
	void Add(double ms) { Sum += ms; Count++; if (ms > Max) Max = ms; }
	ttstr Text(const tjs_char *name) const
	{
		char buf[96];
		snprintf(buf, sizeof buf, " avg %.2f max %.2f ms (%d)", Count ? Sum / Count : 0.0, Max, Count);
		return ttstr(name) + ttstr(buf);
	}
};
static std::atomic<long long> TVP3dvnMovieAudioNs(0);   // MP2 decoding, all threads

static void TVP3dvnMpegLoad(plm_buffer_t *self, void *user)
{
	tTJSBinaryStream *stream = (tTJSBinaryStream *)user;
	if (self->discard_read_bytes) plm_buffer_discard_read_bytes(self);
	size_t room = self->capacity - self->length;
	tjs_uint got = room ? stream->Read(self->bytes + self->length, (tjs_uint)room) : 0;
	self->length += got;
	if (got == 0) self->has_ended = TRUE;
}

static void TVP3dvnMpegSeek(plm_buffer_t *self, size_t offset, void *user)
{
	((tTJSBinaryStream *)user)->Seek((tjs_int64)offset, TJS_BS_SEEK_SET);
}

static size_t TVP3dvnMpegTell(plm_buffer_t *self, void *user)
{
	return (size_t)((tTJSBinaryStream *)user)->GetPosition();
}

// Opens storage `name` for pl_mpeg; returns NULL (stream closed) when it is not an MPEG-1 file.
static plm_t *TVP3dvnMpegOpen(const ttstr &name, tTJSBinaryStream *&stream)
{
	stream = TVPCreateStream(name, TJS_BS_READ);   // throws when missing
	plm_buffer_t *buffer = plm_buffer_create_with_callbacks(TVP3dvnMpegLoad, TVP3dvnMpegSeek,
		TVP3dvnMpegTell, (size_t)stream->GetSize(), stream);
	plm_t *plm = buffer ? plm_create_with_buffer(buffer, TRUE) : NULL;
	if (!plm || !plm_has_headers(plm))
	{
		if (plm) plm_destroy(plm);
		delete stream;
		stream = NULL;
		return NULL;
	}
	return plm;
}

//---------------------------------------------------------------------------
// the sound: a wave decoder for "<movie storage>.3dvnaudio"
//---------------------------------------------------------------------------
static const tjs_char *const TVP3dvnMovieAudioExt = TJS_W(".3dvnaudio");

class tTVPWD_3dvnMovieAudio : public tTVPWaveDecoder
{
	tTJSBinaryStream *Stream;
	plm_t *Plm;
	tTVPWaveFormat Format;
	std::vector<tjs_int16> Pending;   // decoded, not yet rendered (interleaved stereo)
	size_t PendingPos;

public:
	tTVPWD_3dvnMovieAudio(tTJSBinaryStream *stream, plm_t *plm) : Stream(stream), Plm(plm), PendingPos(0)
	{
		plm_set_video_enabled(Plm, FALSE);
		plm_set_audio_enabled(Plm, TRUE);
		Format.SamplesPerSec = plm_get_samplerate(Plm);
		Format.Channels = 2;   // pl_mpeg always gives stereo
		Format.BitsPerSample = 16;
		Format.BytesPerSample = 2;
		double duration = plm_get_duration(Plm);
		Format.TotalSamples = duration > 0 ? (tjs_uint64)(duration * Format.SamplesPerSec) : 0;
		Format.TotalTime = duration > 0 ? (tjs_uint64)(duration * 1000) : 0;
		Format.SpeakerConfig = 0;
		Format.IsFloat = false;
		Format.Seekable = false;
		plm_rewind(Plm);
	}
	~tTVPWD_3dvnMovieAudio()
	{
		plm_destroy(Plm);
		delete Stream;
	}
	void GetFormat(tTVPWaveFormat &format) { format = Format; }
	bool Render(void *buf, tjs_uint bufsamplelen, tjs_uint &rendered)
	{
		tjs_int16 *out = (tjs_int16 *)buf;
		tjs_uint done = 0;
		TVP3dvnProfScope prof(TVP3DVN_PROF_MOVIE);
		double t0 = TVP3dvnProfOn ? TVP3dvnProfNow() : 0;
		while (done < bufsamplelen)
		{
			if (PendingPos * 2 >= Pending.size())
			{
				plm_samples_t *samples = plm_decode_audio(Plm);
				if (!samples) break;
				Pending.resize(samples->count * 2);
				for (size_t i = 0; i < Pending.size(); i++)
				{
					float v = samples->interleaved[i] * 32767.0f;
					Pending[i] = (tjs_int16)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
				}
				PendingPos = 0;
			}
			size_t n = std::min((size_t)(bufsamplelen - done), Pending.size() / 2 - PendingPos);
			memcpy(out + done * 2, &Pending[PendingPos * 2], n * 2 * sizeof(tjs_int16));
			done += (tjs_uint)n;
			PendingPos += n;
		}
		rendered = done;
		if (TVP3dvnProfOn) TVP3dvnMovieAudioNs += (long long)((TVP3dvnProfNow() - t0) * 1e6);
		return done == bufsamplelen;
	}
	bool SetPosition(tjs_uint64 samplepos)
	{
		if (samplepos != 0) return false;
		plm_rewind(Plm);
		Pending.clear();
		PendingPos = 0;
		return true;
	}
};

class tTVPWDC_3dvnMovieAudio : public tTVPWaveDecoderCreator
{
public:
	tTVPWaveDecoder *Create(const ttstr &storagename, const ttstr &extension)
	{
		if (extension != TVP3dvnMovieAudioExt) return NULL;
		ttstr movie(storagename.c_str(), storagename.GetLen() - (tjs_int)TJS_strlen(TVP3dvnMovieAudioExt));
		tTJSBinaryStream *stream = NULL;
		plm_t *plm = TVP3dvnMpegOpen(movie, stream);
		if (!plm) return NULL;
		if (plm_get_num_audio_streams(plm) < 1 || plm_get_samplerate(plm) <= 0)
		{
			plm_destroy(plm);
			delete stream;
			return NULL;
		}
		TVPAddLog(ttstr(TJS_W("(3DVN) movie sound: MP2, ")) + ttstr((tjs_int)plm_get_samplerate(plm)) + TJS_W(" Hz"));
		return new tTVPWD_3dvnMovieAudio(stream, plm);
	}
};

static tTVPWDC_3dvnMovieAudio TVP3dvnMovieAudioCreator;

//---------------------------------------------------------------------------
// small TJS helpers
//---------------------------------------------------------------------------
static void TVP3dvnSet(iTJSDispatch2 *obj, const tjs_char *name, const tTJSVariant &value)
{
	tTJSVariant v(value);
	obj->PropSet(0, name, NULL, &v, obj);
}

static void TVP3dvnCall(iTJSDispatch2 *obj, const tjs_char *name, tjs_int count = 0, tTJSVariant **args = NULL)
{
	obj->FuncCall(0, name, NULL, NULL, count, args, obj);
}

static void TVP3dvnRelease(iTJSDispatch2 *&obj, bool invalidate)
{
	if (!obj) return;
	iTJSDispatch2 *o = obj;
	obj = NULL;
	try
	{
		if (invalidate) o->Invalidate(0, NULL, NULL, o);
	}
	catch (...)
	{
	}
	o->Release();
}

//---------------------------------------------------------------------------
// one open movie
//---------------------------------------------------------------------------
// a decoded picture waiting to be shown (Y, Cb, Cr planes as pl_mpeg made them)
struct tTVP3dvnMovieFrame
{
	std::vector<uint8_t> Y, Cb, Cr;
	int YStride = 0, CStride = 0;
	tjs_int Number = 0;
};

struct tTVP3dvnMovie : public tTVPContinuousEventCallbackIntf
{
	ttstr Name;
	tTJSBinaryStream *Stream = NULL;
	plm_t *Plm = NULL;   // the worker's while it runs; others take DecodeLock
	int Width = 0, Height = 0;
	double Fps = 30;
	tjs_int Frames = 0;
	bool HasAudio = false;
	std::vector<tjs_uint32> Pixels;   // a frame as 0xAARRGGBB, when it is resized or drawn twice
	tjs_int PixelsFrame = -1;          // the frame in Pixels

	tjs_int Decoded = 0;   // frames taken from the decoder since the start (the next frame's number)
	tjs_int Shown = -1;    // the frame on screen
	bool Running = false;   // the clock runs (hook registered)
	tjs_uint64 ClockBase = 0;
	double ClockOffset = 0;   // movie time at ClockBase

	// the decoder thread: decodes ahead into a ring of RingSize pictures, in order; the main
	// thread takes from Ready the newest picture due by the clock (the older ones are dropped)
	// and turns it into pixels in the layer. Locks: DecodeLock (Plm, NextNumber; held by the
	// worker while it decodes one picture, by the main thread to rewind / seek) before RingLock
	// (Ready, Free, Eos, Quit, the decode timings).
	static const int RingSize = 4;
	tTVP3dvnMovieFrame Ring[RingSize];
	std::deque<int> Ready;      // decoded, oldest first
	std::vector<int> Free;
	bool Eos = false;           // the decoder is at the end
	bool Quit = false;
	tjs_int NextNumber = 0;     // the number of the decoder's next picture
	std::mutex DecodeLock, RingLock;
	std::condition_variable RingCond;   // a slot freed, a seek, quit
	std::thread Worker;

	iTJSDispatch2 *Audio = NULL;   // WaveSoundBuffer
	bool AudioPaused = false;
	iTJSDispatch2 *OverlayLayer = NULL;   // overlay / mixer modes

	std::function<void()> Tick;

	// profiler: per picture (decoding and copying it on the decoder thread, into the layer on the
	// main thread), per tick (main thread)
	tTVP3dvnMovieStat StDecode, StCopy, StDraw, StTick;
	void PrintStats()
	{
		if (!TVP3dvnProfOn || StTick.Count == 0) return;
		std::lock_guard<std::mutex> rl(RingLock);
		TVPAddImportantLog(ttstr(TJS_W("(3DVN) movie prof: decoder thread: ")) + StDecode.Text(TJS_W("decode")) +
			StCopy.Text(TJS_W(", copy")) + TJS_W("; main thread: ") + StDraw.Text(TJS_W("into the layer")) +
			StTick.Text(TJS_W(", tick")) + TJS_W("; sound decode ") +
			ttstr((tjs_int)(TVP3dvnMovieAudioNs.exchange(0) / 1000000)) + TJS_W(" ms"));
		StDecode = StCopy = StDraw = StTick = tTVP3dvnMovieStat();
	}

	~tTVP3dvnMovie()
	{
		StopWorker();
		PrintStats();
		SetRunning(false);
		TVP3dvnRelease(Audio, true);
		TVP3dvnRelease(OverlayLayer, true);
		if (Plm) plm_destroy(Plm);
		delete Stream;
	}
	void StartWorker()
	{
		Free.clear();
		for (int i = 0; i < RingSize; i++) Free.push_back(i);
		Worker = std::thread([this]() { WorkerRun(); });
	}
	void StopWorker()
	{
		if (!Worker.joinable()) return;
		{
			std::lock_guard<std::mutex> rl(RingLock);
			Quit = true;
		}
		RingCond.notify_all();
		Worker.join();
	}
	void WorkerRun()
	{
		for (;;)
		{
			int slot;
			{
				std::unique_lock<std::mutex> rl(RingLock);
				RingCond.wait(rl, [this]() { return Quit || (!Free.empty() && !Eos); });
				if (Quit) return;
				slot = Free.back();
				Free.pop_back();
			}
			std::lock_guard<std::mutex> dl(DecodeLock);
			TVP3dvnProfScope prof(TVP3DVN_PROF_MOVIE);   // "+bg" in the profiler's line
			double t0 = TVP3dvnProfOn ? TVP3dvnProfNow() : 0;
			plm_frame_t *f = NULL;
			try
			{
				f = plm_decode_video(Plm);
			}
			catch (...)
			{
				// the storage failed to read: as the end of the movie (not thrown on this thread)
			}
			double t1 = TVP3dvnProfOn ? TVP3dvnProfNow() : 0;
			if (f)
			{
				tTVP3dvnMovieFrame &d = Ring[slot];
				d.YStride = f->y.width;
				d.CStride = f->cb.width;
				d.Y.assign(f->y.data, f->y.data + (size_t)f->y.width * f->y.height);
				d.Cb.assign(f->cb.data, f->cb.data + (size_t)f->cb.width * f->cb.height);
				d.Cr.assign(f->cr.data, f->cr.data + (size_t)f->cr.width * f->cr.height);
				d.Number = NextNumber++;
			}
			std::lock_guard<std::mutex> rl(RingLock);
			if (TVP3dvnProfOn)
			{
				StDecode.Add(t1 - t0);
				if (f) StCopy.Add(TVP3dvnProfNow() - t1);
			}
			if (f) Ready.push_back(slot);
			else
			{
				Eos = true;
				Free.push_back(slot);
			}
		}
	}
	// the decoder to another place (pl_mpeg's rewind / seek in `move`), `next` the number of the
	// picture it decodes next; the decoded pictures are dropped. Waits for a picture being decoded.
	void Seek(const std::function<void()> &move, tjs_int next)
	{
		std::lock_guard<std::mutex> dl(DecodeLock);
		{
			std::lock_guard<std::mutex> rl(RingLock);
			for (int i : Ready) Free.push_back(i);
			Ready.clear();
			Eos = false;
		}
		move();
		NextNumber = next;
		RingCond.notify_all();
	}
	// main thread: the newest picture due at frame `target` (taken out of the ring: give it back
	// with Release), -1 when none is; `ended`: all pictures were taken and the clock is past them
	int Take(tjs_int target, bool &ended)
	{
		int slot = -1;
		{
			std::lock_guard<std::mutex> rl(RingLock);
			while (!Ready.empty() && Ring[Ready.front()].Number <= target)
			{
				if (slot >= 0) Free.push_back(slot);   // dropped (late)
				slot = Ready.front();
				Ready.pop_front();
			}
			if (slot >= 0) Decoded = Ring[slot].Number + 1;
			ended = Ready.empty() && Eos && Decoded <= target;
		}
		RingCond.notify_all();
		return slot;
	}
	void Release(int slot)
	{
		if (slot < 0) return;
		{
			std::lock_guard<std::mutex> rl(RingLock);
			Free.push_back(slot);
		}
		RingCond.notify_all();
	}

	void TJS_INTF_METHOD OnContinuousCallback(tjs_uint64 tick)
	{
		if (Tick) Tick();
	}
	void SetRunning(bool run)
	{
		if (run == Running) return;
		if (run)
		{
			ClockBase = TVPGetTickCount();
			TVPAddContinuousEventHook(this);
		}
		else
		{
			ClockOffset = Now();
			TVPRemoveContinuousEventHook(this);
		}
		Running = run;
	}
	double Now() const
	{
		return Running ? ClockOffset + (double)(TVPGetTickCount() - ClockBase) / 1000.0 : ClockOffset;
	}
	void Restart(double seconds)   // the clock (and the decoder's position) from `seconds`
	{
		ClockOffset = seconds;
		ClockBase = TVPGetTickCount();
	}
	void Rewind()
	{
		Seek([this]() { plm_rewind(Plm); }, 0);
		Decoded = 0;
		Restart(0);
	}
	// picture `f` to pixels: into `dest` (pitch bytes a row) at the movie's size
	void Convert(const tTVP3dvnMovieFrame &f, tjs_uint8 *dest, tjs_int pitch)
	{
		TVP3dvnYuvToBgra(&f.Y[0], f.YStride, &f.Cb[0], &f.Cr[0], f.CStride, Width, Height, dest, (int)pitch);
	}
	// the picture into a layer: its image becomes the picture (resized to w x h, nearest pixel);
	// at the movie's size straight into the layer's pixels (`direct`), else through Pixels
	void Draw(tTJSNI_BaseLayer *layer, tjs_int w, tjs_int h, const tTVP3dvnMovieFrame &f, bool direct)
	{
		if (!layer || w <= 0 || h <= 0) return;
		if ((tjs_int)layer->GetImageWidth() != w || (tjs_int)layer->GetImageHeight() != h)
			layer->SetImageSize(w, h);
		if ((tjs_int)layer->GetWidth() != w || (tjs_int)layer->GetHeight() != h)
			layer->SetSize(w, h);
		tjs_uint8 *base = (tjs_uint8 *)layer->GetMainImagePixelBufferForWrite();
		tjs_int pitch = layer->GetMainImagePixelBufferPitch();
		if (!base) return;
		if (direct && w == Width && h == Height)
			Convert(f, base, pitch);
		else
		{
			if (PixelsFrame != f.Number || Pixels.size() != (size_t)Width * Height)
			{
				if (Pixels.size() != (size_t)Width * Height) Pixels.assign((size_t)Width * Height, 0xff000000);
				Convert(f, (tjs_uint8 *)&Pixels[0], Width * 4);
				PixelsFrame = f.Number;
			}
			for (tjs_int y = 0; y < h; y++)
			{
				tjs_uint32 *dst = (tjs_uint32 *)(base + (tjs_intptr_t)y * pitch);
				const tjs_uint32 *src = &Pixels[(size_t)(h == Height ? y : (tjs_int)((tjs_int64)y * Height / h)) * Width];
				if (w == Width)
					memcpy(dst, src, (size_t)w * 4);
				else
					for (tjs_int x = 0; x < w; x++) dst[x] = src[(tjs_int64)x * Width / w];
			}
		}
		layer->Update(false);
	}
	void StartAudio(tTJSNI_Window *window, tjs_int volume, tjs_int pan)
	{
		if (!HasAudio || !window) return;
		if (Audio && AudioPaused)
		{
			TVP3dvnSet(Audio, TJS_W("paused"), tTJSVariant(false));
			AudioPaused = false;
			return;
		}
		TVP3dvnRelease(Audio, true);
		try
		{
			tTJSVariant buffer;
			TVPExecuteExpression(TJS_W("new WaveSoundBuffer(this)"), window->GetOwnerNoAddRef(), &buffer);
			Audio = buffer.AsObject();
			tTJSVariant name(Name + TVP3dvnMovieAudioExt);
			tTJSVariant *args[] = { &name };
			TVP3dvnCall(Audio, TJS_W("open"), 1, args);
			TVP3dvnSet(Audio, TJS_W("volume"), tTJSVariant(volume));
			TVP3dvnSet(Audio, TJS_W("pan"), tTJSVariant(pan));
			TVP3dvnCall(Audio, TJS_W("play"));
			AudioPaused = false;
		}
		catch (eTJS &e)
		{
			TVPAddLog(ttstr(TJS_W("(3DVN) movie: no sound: ")) + e.GetMessage());
			TVP3dvnRelease(Audio, true);
		}
	}
	void PauseAudio()
	{
		if (!Audio || AudioPaused) return;
		TVP3dvnSet(Audio, TJS_W("paused"), tTJSVariant(true));
		AudioPaused = true;
	}
	void StopAudio()
	{
		if (!Audio) return;
		try { TVP3dvnCall(Audio, TJS_W("stop")); } catch (...) {}
		TVP3dvnRelease(Audio, true);
		AudioPaused = false;
	}
};

static std::map<const tTJSNI_VideoOverlay *, tTVP3dvnMovie *> TVP3dvnMovies;
static tTVP3dvnMovie *TVP3dvnMovieOf(const tTJSNI_VideoOverlay *ovl)
{
	std::map<const tTJSNI_VideoOverlay *, tTVP3dvnMovie *>::iterator i = TVP3dvnMovies.find(ovl);
	return i == TVP3dvnMovies.end() ? NULL : i->second;
}
// volume and balance per overlay (they outlive open / close)
static std::map<const tTJSNI_VideoOverlay *, std::pair<tjs_int, tjs_int> > TVP3dvnMovieSound;

//---------------------------------------------------------------------------
// test aid: -3dvn-test-eval / -3dvn-test-evaldelay
//---------------------------------------------------------------------------
struct tTVP3dvnTestEval : public tTVPContinuousEventCallbackIntf
{
	ttstr Expression;
	tjs_uint64 At = 0;
	void TJS_INTF_METHOD OnContinuousCallback(tjs_uint64 tick)
	{
		if (tick < At) return;
		TVPRemoveContinuousEventHook(this);
		TVPAddLog(ttstr(TJS_W("(3DVN) test eval: ")) + Expression);
		try
		{
			TVPExecuteExpression(Expression);
		}
		catch (eTJS &e)
		{
			TVPAddLog(ttstr(TJS_W("(3DVN) test eval failed: ")) + e.GetMessage());
		}
	}
};

void TVP3dvnStartTestEval()   // also from the prelude (Builtin3dvn.cpp): armed at start
{
	static bool started = false;
	if (started) return;
	started = true;
	tTJSVariant expr, delay;
	if (!TVPGetCommandLine(TJS_W("-3dvn-test-eval"), &expr)) return;
	static tTVP3dvnTestEval eval;
	eval.Expression = expr;
	tjs_int ms = TVPGetCommandLine(TJS_W("-3dvn-test-evaldelay"), &delay) ? (tjs_int)delay : 10000;
	TVPStartTickCount();
	eval.At = TVPGetTickCount() + ms;
	TVPAddContinuousEventHook(&eval);
}

//---------------------------------------------------------------------------
static std::vector<tTJSNI_VideoOverlay *> TVPVideoOverlayVector;
//---------------------------------------------------------------------------
static void TVPAddVideOverlay(tTJSNI_VideoOverlay *ovl)
{
	TVPVideoOverlayVector.push_back(ovl);
}
//---------------------------------------------------------------------------
static void TVPRemoveVideoOverlay(tTJSNI_VideoOverlay *ovl)
{
	std::vector<tTJSNI_VideoOverlay*>::iterator i;
	i = std::find(TVPVideoOverlayVector.begin(), TVPVideoOverlayVector.end(), ovl);
	if(i != TVPVideoOverlayVector.end())
		TVPVideoOverlayVector.erase(i);
}
//---------------------------------------------------------------------------
static void TVPShutdownVideoOverlay()
{
	std::vector<tTJSNI_VideoOverlay*> all(TVPVideoOverlayVector);
	for (tTJSNI_VideoOverlay *ovl : all) ovl->Shutdown();
}
static tTVPAtExit TVPShutdownVideoOverlayAtExit
	(TVP_ATEXIT_PRI_PREPARE, TVPShutdownVideoOverlay);

//---------------------------------------------------------------------------
// tTJSNI_VideoOverlay
//---------------------------------------------------------------------------
tTJSNI_VideoOverlay::tTJSNI_VideoOverlay()
: EventQueue(this,&tTJSNI_VideoOverlay::WndProc)
{
	VideoOverlay = NULL;
	Rect.left = 0;
	Rect.top = 0;
	Rect.right = 320;
	Rect.bottom = 240;
	Visible = false;
#ifdef _WIN32
	OwnerWindow = NULL;
	Bitmap[0] = Bitmap[1] = NULL;
	BmpBits[0] = BmpBits[1] = NULL;
#endif
	LocalTempStorageHolder = NULL;
	EventQueue.Allocate();
	Layer1 = NULL;
	Layer2 = NULL;
	Mode = vomOverlay;
	Loop = false;
	IsPrepare = false;
	SegLoopStartFrame = -1;
	SegLoopEndFrame = -1;
	IsEventPast = false;
	EventFrame = -1;

	static bool registered = false;
	if (!registered)
	{
		TVPRegisterWaveDecoderCreator(&TVP3dvnMovieAudioCreator);
		registered = true;
	}
	TVP3dvnStartTestEval();
}
//---------------------------------------------------------------------------
tjs_error TJS_INTF_METHOD
tTJSNI_VideoOverlay::Construct(tjs_int numparams, tTJSVariant **param,
		iTJSDispatch2 *tjs_obj)
{
	tjs_error hr = inherited::Construct(numparams, param, tjs_obj);
	if(TJS_FAILED(hr)) return hr;
	TVPAddVideOverlay(this);
	return TJS_S_OK;
}
//---------------------------------------------------------------------------
void TJS_INTF_METHOD tTJSNI_VideoOverlay::Invalidate()
{
	inherited::Invalidate();
	Close();
	TVPRemoveVideoOverlay(this);
	TVP3dvnMovieSound.erase(this);
	EventQueue.Deallocate();
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Open(const ttstr &_name)
{
	Close();
	if(!Window) TVPThrowExceptionMessage(TVPWindowAlreadyMissing);

	ttstr name(_name);
	const tjs_char *q = TJS_strchr(name.c_str(), TJS_W('?'));
	if (q) name = ttstr(name.c_str(), (tjs_int)(q - name.c_str()));

	tTVP3dvnMovie *m = new tTVP3dvnMovie();
	m->Name = TVPGetPlacedPath(name);
	if (m->Name.IsEmpty()) m->Name = name;
	m->Plm = TVP3dvnMpegOpen(m->Name, m->Stream);
	if (!m->Plm || plm_get_num_video_streams(m->Plm) < 1 || plm_get_width(m->Plm) <= 0)
	{
		delete m;
		TVPThrowExceptionMessage(TJS_W("(3DVN) not an MPEG-1 movie (.mpg): %1"), name);
	}
	m->HasAudio = plm_get_num_audio_streams(m->Plm) > 0;
	plm_set_audio_enabled(m->Plm, FALSE);
	m->Width = plm_get_width(m->Plm);
	m->Height = plm_get_height(m->Plm);
	m->Fps = plm_get_framerate(m->Plm);
	if (m->Fps <= 0) m->Fps = 30;
	m->Frames = (tjs_int)(plm_get_duration(m->Plm) * m->Fps + 0.5);
	plm_rewind(m->Plm);
	m->StartWorker();   // decodes the first pictures already
	TVP3dvnMovies[this] = m;

	if (Mode != vomLayer)
	{
		// overlay / mixer: a layer of our own on top of everything, clicks pass through
		try
		{
			tTJSVariant layer;
			TVPExecuteExpression(TJS_W("new Layer(this, this.primaryLayer)"), Window->GetOwnerNoAddRef(), &layer);
			m->OverlayLayer = layer.AsObject();
			TVP3dvnSet(m->OverlayLayer, TJS_W("name"), tTJSVariant(TJS_W("3DVN movie")));
			TVP3dvnSet(m->OverlayLayer, TJS_W("type"), tTJSVariant((tjs_int)ltOpaque));
			TVP3dvnSet(m->OverlayLayer, TJS_W("hitThreshold"), tTJSVariant((tjs_int)256));
			TVP3dvnSet(m->OverlayLayer, TJS_W("absolute"), tTJSVariant((tjs_int)10000000));
			TVP3dvnSet(m->OverlayLayer, TJS_W("visible"), tTJSVariant(false));
		}
		catch (eTJS &e)
		{
			TVPAddLog(ttstr(TJS_W("(3DVN) movie: no overlay layer: ")) + e.GetMessage());
			TVP3dvnRelease(m->OverlayLayer, true);
		}
		SetRectangleToVideoOverlay();
	}

	TVPAddLog(ttstr(TJS_W("(3DVN) movie: ")) + m->Name + TJS_W(", ") + ttstr((tjs_int)m->Width) +
		TJS_W("x") + ttstr((tjs_int)m->Height) + TJS_W(", ") + ttstr((tjs_int)(m->Fps + 0.5)) +
		TJS_W(" fps, ") + ttstr(m->Frames) + TJS_W(" frames, ") + (m->HasAudio ? TJS_W("MP2 sound") : TJS_W("no sound")) +
		(Mode == vomLayer ? TJS_W(", layer mode") : TJS_W(", overlay mode")));

	// the clock's work, here so that it may use this object's members
	m->Tick = [this, m]()
	{
		if (TVP3dvnMovieOf(this) != m) return;
		double t = m->Now();
		tjs_int target = IsPrepare ? 0 : (tjs_int)(t * m->Fps);
		TVP3dvnProfScope prof(TVP3DVN_PROF_MOVIE);   // into the layer (Profile3dvn.h; decoding: "+bg")
		struct TickTime
		{
			tTVP3dvnMovie *M; double T0;
			TickTime(tTVP3dvnMovie *m) : M(m), T0(TVP3dvnProfOn ? TVP3dvnProfNow() : 0) {}
			~TickTime() { if (TVP3dvnProfOn) M->StTick.Add(TVP3dvnProfNow() - T0); }
		} ticktime(m);
		bool ended = false;
		int slot = m->Take(target, ended);
		if (slot >= 0)
		{
			const tTVP3dvnMovieFrame &frame = m->Ring[slot];
			tjs_int number = frame.Number;
			if (!IsPrepare && SegLoopEndFrame > 0 && number >= SegLoopEndFrame)
			{
				m->Release(slot);
				SetFrame(SegLoopStartFrame > 0 ? SegLoopStartFrame : 0);
				FirePeriodEvent(perSegLoop);
				return;
			}
			double t0 = TVP3dvnProfOn ? TVP3dvnProfNow() : 0;
			m->Shown = number;
			if (Mode == vomLayer)
			{
				m->Draw(Layer1, m->Width, m->Height, frame, true);
				m->Draw(Layer2, m->Width, m->Height, frame, true);
			}
			else if (m->OverlayLayer)
			{
				tTJSNI_BaseLayer *l = NULL;
				if (TJS_SUCCEEDED(m->OverlayLayer->NativeInstanceSupport(TJS_NIS_GETINSTANCE,
					tTJSNC_Layer::ClassID, (iTJSNativeInstance**)&l)))
					m->Draw(l, Rect.get_width(), Rect.get_height(), frame, true);
			}
			m->Release(slot);
			if (TVP3dvnProfOn) m->StDraw.Add(TVP3dvnProfNow() - t0);
			FireFrameUpdateEvent(number);
			if (TVP3dvnMovieOf(this) != m) return;
			if (IsPrepare)
			{
				FirePeriodEvent(perPrepare);
				if (TVP3dvnMovieOf(this) != m) return;
				Pause();
				Rewind();
				IsPrepare = false;
				return;
			}
			if (EventFrame >= 0 && !IsEventPast && number >= EventFrame)
			{
				EventFrame = -1;
				FirePeriodEvent(perPeriod);
				if (TVP3dvnMovieOf(this) != m) return;
			}
		}
		if (ended)
		{
			if (Loop)
			{
				m->StopAudio();
				m->Rewind();
				m->StartAudio(Window, GetAudioVolume(), GetAudioBalance());
				FirePeriodEvent(perLoop);
			}
			else
			{
				m->SetRunning(false);
				m->StopAudio();
				TVPAddLog(ttstr(TJS_W("(3DVN) movie: played to the end, ")) + ttstr(m->Decoded) +
					TJS_W(" frames in ") + ttstr((tjs_int)(m->Now() * 1000)) + TJS_W(" ms"));
				m->PrintStats();
				SetStatusAsync(tTVPVideoOverlayStatus::Stop);   // all played
			}
		}
	};

	SetStatus(tTVPVideoOverlayStatus::Stop);
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Close()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (m)
	{
		TVP3dvnMovies.erase(this);
		delete m;
	}
	IsPrepare = false;
	SetStatus(tTVPVideoOverlayStatus::Unload);
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Shutdown()
{
	// closes the movie without firing events
	bool c = CanDeliverEvents;
	CanDeliverEvents = false;
	try
	{
		Close();
	}
	catch(...)
	{
		CanDeliverEvents = c;
		throw;
	}
	CanDeliverEvents = c;
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Disconnect()
{
	Shutdown();
	Window = NULL;
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Play()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m) return;
	m->SetRunning(true);
	if (!IsPrepare) m->StartAudio(Window, GetAudioVolume(), GetAudioBalance());
	SetStatus(tTVPVideoOverlayStatus::Play);
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Stop()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m) return;
	m->SetRunning(false);
	m->StopAudio();
	m->Rewind();
	SetStatus(tTVPVideoOverlayStatus::Stop);
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::Pause()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m) return;
	m->SetRunning(false);
	m->PauseAudio();
	SetStatus(tTVPVideoOverlayStatus::Pause);
}
void tTJSNI_VideoOverlay::Rewind()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m) return;
	bool audio = m->Audio != NULL;
	m->StopAudio();
	m->Rewind();
	if (audio && m->Running) m->StartAudio(Window, GetAudioVolume(), GetAudioBalance());
	if( EventFrame >= 0 && IsEventPast )
		IsEventPast = false;
}
void tTJSNI_VideoOverlay::Prepare()
{
	// shows the first frame (layer mode), then waits paused: onPeriod(perPrepare)
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (m && Mode == vomLayer)
	{
		Pause();
		Rewind();
		IsPrepare = true;
		Play();
	}
}
void tTJSNI_VideoOverlay::SetSegmentLoop( int comeFrame, int goFrame )
{
	SegLoopStartFrame = comeFrame;
	SegLoopEndFrame = goFrame;
}
void tTJSNI_VideoOverlay::SetPeriodEvent( int eventFrame )
{
	EventFrame = eventFrame;
	IsEventPast = eventFrame <= GetFrame();
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::SetRectangleToVideoOverlay()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m || !m->OverlayLayer) return;
	try
	{
		tTJSVariant l(Rect.left), t(Rect.top), w(Rect.get_width()), h(Rect.get_height());
		tTJSVariant *args[] = { &l, &t, &w, &h };
		TVP3dvnCall(m->OverlayLayer, TJS_W("setPos"), 2, args);
		TVP3dvnCall(m->OverlayLayer, TJS_W("setSize"), 2, args + 2);
		TVP3dvnCall(m->OverlayLayer, TJS_W("setImageSize"), 2, args + 2);
		TVP3dvnSet(m->OverlayLayer, TJS_W("visible"), tTJSVariant(Visible));
	}
	catch (eTJS &e)
	{
		TVPAddLog(ttstr(TJS_W("(3DVN) movie overlay: ")) + e.GetMessage());
	}
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::SetPosition(tjs_int left, tjs_int top)
{
	Rect.set_offsets(left, top);
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetSize(tjs_int width, tjs_int height)
{
	Rect.set_size(width, height);
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetBounds(const tTVPRect & rect)
{
	Rect = rect;
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetLeft(tjs_int l)
{
	Rect.set_offsets(l, Rect.top);
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetTop(tjs_int t)
{
	Rect.set_offsets(Rect.left, t);
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetWidth(tjs_int w)
{
	Rect.right = Rect.left + w;
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetHeight(tjs_int h)
{
	Rect.bottom = Rect.top + h;
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::SetVisible(bool b)
{
	Visible = b;
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::ResetOverlayParams()
{
	SetRectangleToVideoOverlay();
}
void tTJSNI_VideoOverlay::DetachVideoOverlay()
{
}
void tTJSNI_VideoOverlay::SetRectOffset(tjs_int ofsx, tjs_int ofsy)
{
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::WndProc( NativeEvent& ev )
{
	EventQueue.HandlerDefault(ev);
}
void tTJSNI_VideoOverlay::ClearWndProcMessages()
{
}
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::SetTimePosition( tjs_uint64 p )
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (m) SetFrame((tjs_int)((double)p / 1000.0 * m->Fps));
}
tjs_uint64 tTJSNI_VideoOverlay::GetTimePosition()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? (tjs_uint64)(m->Now() * 1000) : 0;
}
void tTJSNI_VideoOverlay::SetFrame( tjs_int f )
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m) return;
	if (f <= 0)
	{
		Rewind();
	}
	else
	{
		double t = f / m->Fps;
		m->Seek([m, t]() { plm_seek_frame(m->Plm, t, TRUE); }, f);   // the next decoded frame is f's
		m->Decoded = f;
		m->Restart(t);
	}
	if( EventFrame >= f && IsEventPast )
		IsEventPast = false;
}
tjs_int tTJSNI_VideoOverlay::GetFrame()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m && m->Shown >= 0 ? m->Shown : 0;
}
void tTJSNI_VideoOverlay::SetStopFrame( tjs_int f )
{
}
void tTJSNI_VideoOverlay::SetDefaultStopFrame()
{
}
tjs_int tTJSNI_VideoOverlay::GetStopFrame()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? m->Frames : 0;
}
tjs_real tTJSNI_VideoOverlay::GetFPS()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? m->Fps : 0;
}
tjs_int tTJSNI_VideoOverlay::GetNumberOfFrame()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? m->Frames : 0;
}
tjs_int64 tTJSNI_VideoOverlay::GetTotalTime()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? (tjs_int64)(m->Frames * 1000 / m->Fps) : 0;
}
void tTJSNI_VideoOverlay::SetLoop( bool b )
{
	Loop = b;
}
void tTJSNI_VideoOverlay::SetLayer1( tTJSNI_BaseLayer *l )
{
	Layer1 = l;
}
void tTJSNI_VideoOverlay::SetLayer2( tTJSNI_BaseLayer *l )
{
	Layer2 = l;
}
void tTJSNI_VideoOverlay::SetMode( tTVPVideoOverlayMode m )
{
	// as krmovie: only before open
	if (!TVP3dvnMovieOf(this)) Mode = m;
}
tjs_real tTJSNI_VideoOverlay::GetPlayRate()
{
	return 1.0;
}
void tTJSNI_VideoOverlay::SetPlayRate(tjs_real r)
{
}
//---------------------------------------------------------------------------
// sound: volume 0..100000, balance -100000..100000 (as WaveSoundBuffer); kept per overlay
//---------------------------------------------------------------------------
tjs_int tTJSNI_VideoOverlay::GetAudioBalance()
{
	std::map<const tTJSNI_VideoOverlay *, std::pair<tjs_int, tjs_int> >::iterator i = TVP3dvnMovieSound.find(this);
	return i == TVP3dvnMovieSound.end() ? 0 : i->second.second;
}
void tTJSNI_VideoOverlay::SetAudioBalance(tjs_int b)
{
	tjs_int v = GetAudioVolume();
	TVP3dvnMovieSound[this] = std::make_pair(v, b);
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (m && m->Audio) TVP3dvnSet(m->Audio, TJS_W("pan"), tTJSVariant(b));
}
tjs_int tTJSNI_VideoOverlay::GetAudioVolume()
{
	std::map<const tTJSNI_VideoOverlay *, std::pair<tjs_int, tjs_int> >::iterator i = TVP3dvnMovieSound.find(this);
	return i == TVP3dvnMovieSound.end() ? 100000 : i->second.first;
}
void tTJSNI_VideoOverlay::SetAudioVolume(tjs_int v)
{
	if (v < 0) v = 0;
	if (v > 100000) v = 100000;
	tjs_int b = GetAudioBalance();
	TVP3dvnMovieSound[this] = std::make_pair(v, b);
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (m && m->Audio) TVP3dvnSet(m->Audio, TJS_W("volume"), tTJSVariant(v));
}
tjs_uint tTJSNI_VideoOverlay::GetNumberOfAudioStream()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m && m->HasAudio ? 1 : 0;
}
void tTJSNI_VideoOverlay::SelectAudioStream(tjs_uint n)
{
}
tjs_int tTJSNI_VideoOverlay::GetEnabledAudioStream()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m && m->HasAudio ? 0 : -1;
}
void tTJSNI_VideoOverlay::DisableAudioStream()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	if (!m) return;
	m->StopAudio();
	m->HasAudio = false;
}
tjs_uint tTJSNI_VideoOverlay::GetNumberOfVideoStream()
{
	return TVP3dvnMovieOf(this) ? 1 : 0;
}
void tTJSNI_VideoOverlay::SelectVideoStream(tjs_uint n)
{
}
tjs_int tTJSNI_VideoOverlay::GetEnabledVideoStream()
{
	return TVP3dvnMovieOf(this) ? 0 : -1;
}
//---------------------------------------------------------------------------
// mixer-only extras (a picture mixed over the video, colour controls): not supported
//---------------------------------------------------------------------------
void tTJSNI_VideoOverlay::SetMixingLayer( tTJSNI_BaseLayer *l ) {}
void tTJSNI_VideoOverlay::ResetMixingBitmap() {}
void tTJSNI_VideoOverlay::SetMixingMovieAlpha( tjs_real a ) {}
tjs_real tTJSNI_VideoOverlay::GetMixingMovieAlpha() { return 1.0; }
void tTJSNI_VideoOverlay::SetMixingMovieBGColor( tjs_uint col ) {}
tjs_uint tTJSNI_VideoOverlay::GetMixingMovieBGColor() { return 0; }
tjs_real tTJSNI_VideoOverlay::GetContrastRangeMin() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetContrastRangeMax() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetContrastDefaultValue() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetContrastStepSize() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetContrast() { return -1.0; }
void tTJSNI_VideoOverlay::SetContrast( tjs_real v ) {}
tjs_real tTJSNI_VideoOverlay::GetBrightnessRangeMin() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetBrightnessRangeMax() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetBrightnessDefaultValue() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetBrightnessStepSize() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetBrightness() { return -1.0; }
void tTJSNI_VideoOverlay::SetBrightness( tjs_real v ) {}
tjs_real tTJSNI_VideoOverlay::GetHueRangeMin() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetHueRangeMax() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetHueDefaultValue() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetHueStepSize() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetHue() { return -1.0; }
void tTJSNI_VideoOverlay::SetHue( tjs_real v ) {}
tjs_real tTJSNI_VideoOverlay::GetSaturationRangeMin() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetSaturationRangeMax() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetSaturationDefaultValue() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetSaturationStepSize() { return -1.0; }
tjs_real tTJSNI_VideoOverlay::GetSaturation() { return -1.0; }
void tTJSNI_VideoOverlay::SetSaturation( tjs_real v ) {}
//---------------------------------------------------------------------------
tjs_int tTJSNI_VideoOverlay::GetOriginalWidth()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? m->Width : 0;
}
tjs_int tTJSNI_VideoOverlay::GetOriginalHeight()
{
	tTVP3dvnMovie *m = TVP3dvnMovieOf(this);
	return m ? m->Height : 0;
}
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// tTJSNC_VideoOverlay::CreateNativeInstance : returns proper instance object
//---------------------------------------------------------------------------
tTJSNativeInstance *tTJSNC_VideoOverlay::CreateNativeInstance()
{
	return new tTJSNI_VideoOverlay();
}
//---------------------------------------------------------------------------
// TVPCreateNativeClass_VideoOverlay
//---------------------------------------------------------------------------
tTJSNativeClass * TVPCreateNativeClass_VideoOverlay()
{
	return new tTJSNC_VideoOverlay();
}
//---------------------------------------------------------------------------
