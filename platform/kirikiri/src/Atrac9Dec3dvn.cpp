// 3DVN: ATRAC9 sound (.at9), as the kratrac9.dll plugin of Fate/hollow ataraxia's English
// patch decodes it: the voices of the PS Vita release (patch_voice.xp3). A KiriKiri wave
// decoder for ".at9" files (RIFF WAVE, WAVE_FORMAT_EXTENSIBLE with the ATRAC9 sub-format),
// decoded by LibAtrac9 (MIT, (C) Alex Barney, https://github.com/Thealexbarney/LibAtrac9),
// fetched at a fixed version by build_linux.sh into src/3dvn/atrac9/.
//
// File layout (as Sony's at9tool writes it, read the same way by VGAudio / vgmstream):
//   "fmt " WAVEFORMATEXTENSIBLE: channels, rate, nBlockAlign = superframe size, then
//          the ATRAC9 GUID, a version and the 4-byte codec config (decoder init data)
//   "fact" total samples, then the input overlap delay and the encoder delay (samples to
//          drop at the start)
//   "data" superframes, each nBlockAlign bytes, decoding to framesInSuperframe * frameSamples
// The file is kept in memory (voices are small) and decoded one superframe at a time.

#ifndef TVP3DVN_ATRAC9_TEST
#include "tjsCommHead.h"
#include "WaveIntf.h"
#include "StorageIntf.h"
#include "DebugIntf.h"
#else   // test/atrac9_test.cpp: the decoder alone
#include <stdint.h>
typedef uint16_t tjs_uint16; typedef uint32_t tjs_uint32; typedef uint64_t tjs_uint64;
typedef unsigned int tjs_uint; typedef int64_t tjs_int64;
struct tTVPWaveFormat { tjs_uint SamplesPerSec, Channels, BitsPerSample, BytesPerSample; tjs_uint64 TotalSamples, TotalTime;
	tjs_uint32 SpeakerConfig; bool IsFloat, Seekable; };
class tTVPWaveDecoder { public: virtual ~tTVPWaveDecoder() {} };
#endif
#include <vector>
#include <string.h>

#include "atrac9/libatrac9.h"

namespace {

const unsigned char Atrac9Guid[16] = {
	0xd2, 0x42, 0xe1, 0x47, 0xba, 0x36, 0x8d, 0x4d, 0x88, 0xfc, 0x61, 0x65, 0x4f, 0x8c, 0x83, 0x6c };

inline tjs_uint32 Le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((tjs_uint32)p[3] << 24); }
inline tjs_uint16 Le16(const unsigned char *p) { return (tjs_uint16)(p[0] | (p[1] << 8)); }

struct At9Info
{
	unsigned channels = 0, rate = 0, blockAlign = 0;
	unsigned char config[4] = {};
	tjs_uint64 totalSamples = 0;   // from "fact" (0: from the data size)
	tjs_uint32 skip = 0;           // encoder delay: samples dropped at the start
	size_t dataOffset = 0, dataSize = 0;
};

bool ParseAt9(const std::vector<unsigned char> &d, At9Info &info)
{
	if (d.size() < 12 || memcmp(&d[0], "RIFF", 4) || memcmp(&d[8], "WAVE", 4)) return false;
	bool fmt = false, fact = false;
	size_t p = 12;
	while (p + 8 <= d.size())
	{
		const unsigned char *c = &d[p];
		size_t size = Le32(c + 4), body = p + 8;
		if (body + size > d.size()) size = d.size() - body;   // a short last chunk: what is there
		if (!memcmp(c, "fmt ", 4) && size >= 0x34)
		{
			const unsigned char *f = &d[body];
			if (Le16(f) != 0xfffe || memcmp(f + 0x18, Atrac9Guid, 16)) return false;
			info.channels = Le16(f + 2);
			info.rate = Le32(f + 4);
			info.blockAlign = Le16(f + 12);
			memcpy(info.config, f + 0x2c, 4);
			fmt = true;
		}
		else if (!memcmp(c, "fact", 4) && size >= 4)
		{
			info.totalSamples = Le32(&d[body]);
			if (size >= 12) info.skip = Le32(&d[body + 8]);
			fact = true;
		}
		else if (!memcmp(c, "data", 4))
		{
			info.dataOffset = body;
			info.dataSize = size;
		}
		p = body + size + (size & 1);
	}
	(void)fact;
	return fmt && info.dataOffset && info.blockAlign && info.channels && info.rate;
}

class tTVPWD_3dvnAtrac9 : public tTVPWaveDecoder
{
	std::vector<unsigned char> Data;
	At9Info Info;
	void *Handle = nullptr;
	Atrac9CodecInfo Codec;
	tTVPWaveFormat Format;
	std::vector<short> Pcm;    // one superframe, interleaved
	size_t PcmPos = 0, PcmLen = 0;   // in samples (granules)
	size_t NextBlock = 0;      // superframe to decode next
	tjs_uint64 ToSkip = 0;     // samples still to drop (encoder delay, seeking)
	tjs_uint64 Left = 0;       // samples still to give

	bool InitDecoder()
	{
		if (Handle) Atrac9ReleaseHandle(Handle);
		Handle = Atrac9GetHandle();
		if (!Handle) return false;
		if (Atrac9InitDecoder(Handle, Info.config) != 0) return false;
		return Atrac9GetCodecInfo(Handle, &Codec) == 0;
	}

	bool DecodeBlock()
	{
		size_t blocks = Info.dataSize / Info.blockAlign;
		if (NextBlock >= blocks) return false;
		const unsigned char *src = &Data[Info.dataOffset + NextBlock * Info.blockAlign];
		size_t used = 0;
		short *out = &Pcm[0];
		for (int i = 0; i < Codec.framesInSuperframe; i++)
		{
			int n = 0;
			if (used >= Info.blockAlign || Atrac9Decode(Handle, src + used, out, &n) != 0)
			{
				// a damaged frame: silence for the rest of the superframe
				memset(out, 0, (size_t)(Codec.framesInSuperframe - i) * Codec.frameSamples * Info.channels * sizeof(short));
				break;
			}
			used += n;
			out += Codec.frameSamples * Info.channels;
		}
		NextBlock++;
		PcmPos = 0;
		PcmLen = (size_t)Codec.framesInSuperframe * Codec.frameSamples;
		return true;
	}

public:
	tTVPWD_3dvnAtrac9(std::vector<unsigned char> &data, const At9Info &info) : Info(info)
	{
		Data.swap(data);
		memset(&Codec, 0, sizeof(Codec));
	}
	~tTVPWD_3dvnAtrac9() { if (Handle) Atrac9ReleaseHandle(Handle); }

	bool Open()
	{
		if (!InitDecoder()) return false;
		if (Codec.channels != (int)Info.channels || Codec.framesInSuperframe <= 0 || Codec.frameSamples <= 0)
			return false;
		Pcm.resize((size_t)Codec.framesInSuperframe * Codec.frameSamples * Info.channels);
		tjs_uint64 decodable = (tjs_uint64)(Info.dataSize / Info.blockAlign) * Codec.framesInSuperframe * Codec.frameSamples;
		if (Info.skip >= decodable) Info.skip = 0;
		tjs_uint64 total = Info.totalSamples;
		if (!total || total > decodable - Info.skip) total = decodable - Info.skip;
		Format.SamplesPerSec = Info.rate;
		Format.Channels = Info.channels;
		Format.BitsPerSample = 16;
		Format.BytesPerSample = 2;
		Format.TotalSamples = total;
		Format.TotalTime = total * 1000 / Info.rate;
		Format.SpeakerConfig = 0;
		Format.IsFloat = false;
		Format.Seekable = true;
		return SetPosition(0);
	}

	void GetFormat(tTVPWaveFormat &format) { format = Format; }

	bool Render(void *buf, tjs_uint bufsamplelen, tjs_uint &rendered)
	{
		short *out = (short *)buf;
		tjs_uint done = 0;
		const unsigned ch = Info.channels;
		while (done < bufsamplelen && Left)
		{
			if (PcmPos >= PcmLen && !DecodeBlock()) { Left = 0; break; }
			size_t avail = PcmLen - PcmPos;
			if (ToSkip)
			{
				size_t n = (size_t)(ToSkip < avail ? ToSkip : avail);
				PcmPos += n; ToSkip -= n;
				continue;
			}
			size_t n = bufsamplelen - done;
			if (n > avail) n = avail;
			if (n > Left) n = (size_t)Left;
			memcpy(out + (size_t)done * ch, &Pcm[PcmPos * ch], n * ch * sizeof(short));
			PcmPos += n; done += (tjs_uint)n; Left -= n;
		}
		rendered = done;
		return Left != 0;
	}

	bool SetPosition(tjs_uint64 samplepos)
	{
		if (samplepos > Format.TotalSamples) return false;
		// decoding restarts one superframe before the one holding the position: the MDCT's
		// overlap is filled again before the samples that are given
		tjs_uint64 per = (tjs_uint64)Codec.framesInSuperframe * Codec.frameSamples;
		tjs_uint64 abs = samplepos + Info.skip;
		size_t block = (size_t)(abs / per);
		if (block) block--;
		if (!InitDecoder()) return false;
		NextBlock = block;
		PcmPos = PcmLen = 0;
		ToSkip = abs - (tjs_uint64)block * per;
		Left = Format.TotalSamples - samplepos;
		return true;
	}
};

#ifndef TVP3DVN_ATRAC9_TEST
class tTVPWDC_3dvnAtrac9 : public tTVPWaveDecoderCreator
{
public:
	tTVPWaveDecoder *Create(const ttstr &storagename, const ttstr &extension)
	{
		if (extension.AsLowerCase() != TJS_W(".at9")) return NULL;
		std::vector<unsigned char> data;
		tTJSBinaryStream *stream = TVPCreateStream(storagename);
		if (!stream) return NULL;
		try
		{
			tjs_uint64 size = stream->GetSize();
			if (size < 64 || size > 0x10000000) { delete stream; return NULL; }
			data.resize((size_t)size);
			stream->ReadBuffer(&data[0], (tjs_uint)size);
		}
		catch (...)
		{
			delete stream;
			return NULL;
		}
		delete stream;
		At9Info info;
		if (!ParseAt9(data, info)) return NULL;
		tTVPWD_3dvnAtrac9 *dec = new tTVPWD_3dvnAtrac9(data, info);
		if (!dec->Open())
		{
			delete dec;
			TVPAddLog(ttstr(TJS_W("(3DVN) ATRAC9: cannot decode ")) + storagename);
			return NULL;
		}
		return dec;
	}
};

tTVPWDC_3dvnAtrac9 Atrac9Creator;
bool Atrac9Registered = false;
#endif

} // namespace

#ifndef TVP3DVN_ATRAC9_TEST
// kratrac9.dll / libatrac9.dll (Kr2Plugins3dvn.cpp): the ".at9" decoder, registered once
void TVP3dvnRegisterAtrac9()
{
	if (Atrac9Registered) return;
	TVPRegisterWaveDecoderCreator(&Atrac9Creator);
	Atrac9Registered = true;
}
#endif
