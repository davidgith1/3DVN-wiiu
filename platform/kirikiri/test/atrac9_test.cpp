// The ATRAC9 decoder of src/Atrac9Dec3dvn.cpp (kratrac9.dll) alone, on .at9 files: decodes
// each whole file in buffers of uneven sizes, compares with a reference decoding when one is
// given (FILE.at9=REF.f32: mono / interleaved 32-bit float, e.g. ffmpeg's), and checks seeking
// (SetPosition to positions inside, the rest compared with the whole decoding).
//   atrac9_test FILE.at9[=REF.f32]...       (built and run by atrac9_test.sh)
#define TVP3DVN_ATRAC9_TEST
#include "../src/Atrac9Dec3dvn.cpp"
#include <cstdio>
#include <cmath>
#include <string>

static std::vector<unsigned char> Load(const std::string &path)
{
	std::vector<unsigned char> d;
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return d;
	fseek(f, 0, SEEK_END); d.resize(ftell(f)); fseek(f, 0, SEEK_SET);
	if (!d.empty() && fread(&d[0], 1, d.size(), f) != d.size()) d.clear();
	fclose(f);
	return d;
}

static std::vector<short> DecodeAll(tTVPWD_3dvnAtrac9 &dec, unsigned ch)
{
	std::vector<short> out;
	static const tjs_uint sizes[] = { 1, 77, 4096, 255, 1024, 3000 };
	std::vector<short> buf(4096 * ch);
	for (int i = 0;; i++)
	{
		tjs_uint n = sizes[i % 6], got = 0;
		bool more = dec.Render(&buf[0], n, got);
		out.insert(out.end(), buf.begin(), buf.begin() + got * ch);
		if (!more) break;
		if (got != n) { printf("  short render without the end\n"); break; }
	}
	return out;
}

int main(int argc, char **argv)
{
	int bad = 0;
	for (int a = 1; a < argc; a++)
	{
		std::string arg = argv[a], ref;
		size_t eq = arg.find('=');
		if (eq != std::string::npos) { ref = arg.substr(eq + 1); arg = arg.substr(0, eq); }
		std::vector<unsigned char> data = Load(arg);
		At9Info info;
		if (!ParseAt9(data, info)) { printf("%s: not an ATRAC9 file\n", arg.c_str()); bad++; continue; }
		tTVPWD_3dvnAtrac9 dec(data, info);
		if (!dec.Open()) { printf("%s: decoder init failed\n", arg.c_str()); bad++; continue; }
		tTVPWaveFormat fmt;
		dec.GetFormat(fmt);
		unsigned ch = fmt.Channels;
		std::vector<short> all = DecodeAll(dec, ch);
		printf("%s: %u Hz, %u ch, %llu samples (%llu ms), decoded %zu, skip %u\n", arg.c_str(), fmt.SamplesPerSec, ch,
			(unsigned long long)fmt.TotalSamples, (unsigned long long)fmt.TotalTime, all.size() / ch, info.skip);
		if (all.size() / ch != fmt.TotalSamples) { printf("  BAD: length\n"); bad++; }
		if (FILE *o = fopen((arg + ".s16").c_str(), "wb")) { fwrite(all.data(), 2, all.size(), o); fclose(o); }   // the decoding, for listening
		if (!ref.empty())
		{
			std::vector<unsigned char> r = Load(ref);
			const float *rf = (const float *)(r.empty() ? NULL : &r[0]);
			size_t rn = r.size() / 4;
			// the reference may keep the encoder delay (ffmpeg does): compared from there too; and
			// ffmpeg's ATRAC9 decoder gives the opposite polarity of LibAtrac9's (inaudible)
			double snr = -999; int maxd = 0; size_t n = 0, lag = 0, inv = 0;
			for (int k = 0; k < 4; k++)
			{
				size_t l = (k & 1) ? (size_t)info.skip * ch : 0;
				double sign = (k & 2) ? -1 : 1;
				if (l >= rn) continue;
				size_t m = rn - l < all.size() ? rn - l : all.size();
				double err = 0, sig = 0; int md = 0;
				for (size_t i = 0; i < m; i++)
				{
					double x = all[i], y = std::floor(sign * rf[l + i] * 32768.0 + 0.5);
					if (y > 32767) y = 32767; if (y < -32768) y = -32768;
					err += (x - y) * (x - y); sig += y * y;
					int d = (int)std::fabs(x - y); if (d > md) md = d;
				}
				double sn = 10 * std::log10(sig / (err + 1e-9));
				if (sn > snr) { snr = sn; maxd = md; n = m; lag = l / ch; inv = k >> 1; }
			}
			printf("  against %s (from its sample %zu%s): %zu samples compared, SNR %.1f dB, largest difference %d\n",
				ref.c_str(), lag, inv ? ", inverted" : "", n / ch, snr, maxd);
			if (snr < 60) { printf("  BAD: differs from the reference\n"); bad++; }
		}
		// seeking: from a few positions on, compared with the whole decoding (the first
		// superframe after the seek point may differ a little: none expected after it)
		tjs_uint64 per = 0;
		for (tjs_uint64 pos : { (tjs_uint64)0, fmt.TotalSamples / 3, fmt.TotalSamples / 2 + 77, fmt.TotalSamples - 1 })
		{
			if (!dec.SetPosition(pos)) { printf("  BAD: seek to %llu\n", (unsigned long long)pos); bad++; continue; }
			std::vector<short> rest = DecodeAll(dec, ch);
			size_t want = (size_t)(fmt.TotalSamples - pos) * ch;
			int maxd = 0;
			for (size_t i = 0; i < rest.size() && i < want; i++)
			{
				int d = std::abs(rest[i] - all[(size_t)pos * ch + i]);
				if (d > maxd) maxd = d;
			}
			printf("  seek %llu: %zu samples, largest difference %d\n", (unsigned long long)pos, rest.size() / ch, maxd);
			if (rest.size() != want || maxd > 2) { printf("  BAD: seek\n"); bad++; }
			(void)per;
		}
	}
	printf(bad ? "%d BAD\n" : "all good\n", bad);
	return bad != 0;
}
