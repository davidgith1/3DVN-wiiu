/* Host test for wrap.c: line breaking with libunibreak (UAX #14), against a fake font in which
 * every ASCII character is 1 unit wide and every other character 2 units (CJK). English text
 * without hyphens or dashes must wrap exactly as the old space-only wrapper (copied below).
 * Run with: make -C tests */
#include <stdio.h>
#include <string.h>

#include "greatest.h"
#include "wrap.h"

static int measured;   /* measure calls */

static float measure(const char *text, size_t length, void *user)
{
	(void)user;
	++measured;
	float width = 0.0f;
	for (size_t i = 0; i < length; ++i) {
		unsigned char c = (unsigned char)text[i];
		if (c < 0x80) width += 1.0f;
		else if (c >= 0xC0) width += 2.0f;   /* a lead byte: one wide character */
	}
	return width;
}

/* The wrapper before libunibreak (ace1305), for comparison. */
static size_t old_next_char(const char *text, size_t index)
{
	++index;
	while (((unsigned char)text[index] & 0xC0) == 0x80) {
		++index;
	}
	return index;
}

static int old_wrap_lines(const char *text, float width, WrapMeasure measure, void *user,
	unsigned short *starts, unsigned short *ends, int capacity, int combine_last)
{
	size_t length = strlen(text);
	size_t pos = 0;
	int count = 0;

	while (pos < length && count < capacity) {
		size_t start = pos;
		while (text[start] == ' ') {
			++start;
		}
		if (start >= length) {
			break;
		}
		size_t end = start;
		size_t next = length;

		if (combine_last && count == capacity - 1) {
			end = length;
		} else {
			size_t cursor = start;
			for (;;) {
				if (cursor >= length) {
					next = length;
					break;
				}
				if (text[cursor] == '\n') {
					next = cursor + 1;
					break;
				}
				size_t word_end = cursor;
				while (text[word_end] == ' ') {
					++word_end;
				}
				while (text[word_end] != '\0' && text[word_end] != ' ' && text[word_end] != '\n') {
					++word_end;
				}
				if (measure(text + start, word_end - start, user) <= width) {
					end = word_end;
					cursor = word_end;
					continue;
				}
				if (end > start) {
					next = end;
					break;
				}
				size_t last = start;
				for (size_t index = start; index < word_end;) {
					size_t following = old_next_char(text, index);
					if (last > start && measure(text + start, following - start, user) > width) {
						break;
					}
					last = following;
					index = following;
				}
				end = last;
				next = last;
				break;
			}
		}

		starts[count] = (unsigned short)start;
		ends[count] = (unsigned short)end;
		++count;
		pos = next;
	}
	return count;
}


/* The lines of `text` at `width`, joined with '|'. */
static const char *wrapped(const char *text, float width)
{
	static char out[2048];
	unsigned short starts[64], ends[64];
	int count = wrap_text_lines(text, width, measure, NULL, starts, ends, 64);
	size_t used = 0;
	for (int i = 0; i < count; ++i) {
		if (i > 0) out[used++] = '|';
		memcpy(out + used, text + starts[i], (size_t)(ends[i] - starts[i]));
		used += (size_t)(ends[i] - starts[i]);
	}
	out[used] = '\0';
	return out;
}

/* `text` wrapped at `width` gives the lines `want` (joined with '|'). */
static enum greatest_test_res expect(const char *text, float width, const char *want)
{
	ASSERT_STR_EQm(text, want, wrapped(text, width));
	PASS();
}

/* No line of `text` wrapped at `width` starts with any of `starters` or ends with any of `enders`. */
static enum greatest_test_res expect_kinsoku(const char *text, float width)
{
	static const char *starters[] = { "。", "、", "」", "』", "）", "！", "？", "っ", "ー", "ゃ", NULL };
	static const char *enders[] = { "「", "『", "（", NULL };
	static char message[256];
	unsigned short starts[64], ends[64];
	int count = wrap_text_lines(text, width, measure, NULL, starts, ends, 64);
	ASSERTm(text, count > 1);
	for (int i = 0; i < count; ++i) {
		ASSERTm(text, measure(text + starts[i], (size_t)(ends[i] - starts[i]), NULL) <= width);
		for (int s = 0; starters[s]; ++s) {
			snprintf(message, sizeof(message), "width %.0f: line %d starts with %s: %s", width, i, starters[s],
				wrapped(text, width));
			ASSERTm(message, !(i > 0 && !strncmp(text + starts[i], starters[s], strlen(starters[s]))));
		}
		for (int e = 0; enders[e]; ++e) {
			size_t n = strlen(enders[e]);
			snprintf(message, sizeof(message), "width %.0f: line %d ends with %s: %s", width, i, enders[e],
				wrapped(text, width));
			ASSERTm(message, !(i + 1 < count && (size_t)(ends[i] - starts[i]) >= n
				&& !strncmp(text + ends[i] - n, enders[e], n)));
		}
	}
	PASS();
}

/* plain English: the same lines as the old wrapper, at every width */
TEST english_as_before(void)
{
	static const char *english[] = {
		"The quick brown fox jumps over the lazy dog, and then it sleeps.",
		"  Leading spaces are skipped,   and runs of spaces   between words too.",
		"\"Is that so?\" she asked. 'Well, I suppose it is.' He didn't answer...",
		"Short.",
		"A line\nwith a break, and another\n\nafter an empty line.",
		"Numbers like 1,000 or 3.14 and (parentheses) stay whole; so do: colons!",
		"Trailing spaces at the end   ",
		"Supercalifragilisticexpialidocious is a long word to split somewhere.",
		NULL,
	};
	static char message[256];
	for (int t = 0; english[t]; ++t) {
		for (int width = 1; width <= 80; ++width) {
			unsigned short s1[256], e1[256], s2[256], e2[256];
			int n1 = old_wrap_lines(english[t], (float)width, measure, NULL, s1, e1, 256, 0);
			int n2 = wrap_text_lines(english[t], (float)width, measure, NULL, s2, e2, 256);
			snprintf(message, sizeof(message), "width %d: \"%s\" now \"%s\"", width, english[t],
				wrapped(english[t], (float)width));
			ASSERTm(message, n1 == n2 && !memcmp(s1, s2, sizeof(s1[0]) * (size_t)n1)
				&& !memcmp(e1, e2, sizeof(e1[0]) * (size_t)n1));
		}
	}
	CHECK_CALL(expect("The quick brown fox", 10, "The quick|brown fox"));
	PASS();
}

/* '\n' always breaks; empty lines stay; a final '\n' adds no line */
TEST line_breaks(void)
{
	CHECK_CALL(expect("one\ntwo three", 100, "one|two three"));
	CHECK_CALL(expect("a\n\nb", 100, "a||b"));
	CHECK_CALL(expect("end\n", 100, "end"));
	CHECK_CALL(expect("crlf\r\nnext", 100, "crlf|next"));
	PASS();
}

/* a word wider than the line is split, at least one character per line */
TEST long_words_split(void)
{
	CHECK_CALL(expect("abcdefghijkl", 5, "abcde|fghij|kl"));
	CHECK_CALL(expect("go abcdefghijkl", 5, "go|abcde|fghij|kl"));
	CHECK_CALL(expect("abc", 0, "a|b|c"));
	CHECK_CALL(expect("日本語", 3, "日|本|語"));
	PASS();
}

/* English: hyphens and dashes are break opportunities */
TEST hyphens_and_dashes(void)
{
	CHECK_CALL(expect("a well-known fact", 8, "a well-|known|fact"));
	CHECK_CALL(expect("wait\xE2\x80\x94what", 6, "wait\xE2\x80\x94|what"));
	PASS();
}

/* Japanese: breaks between characters (2 units each), with kinsoku: 。 and 」 never start a
   line, 「 never ends one, small kana and ー never start one */
TEST japanese_kinsoku(void)
{
	CHECK_CALL(expect("あいうえおかきくけこ", 10, "あいうえお|かきくけこ"));
	CHECK_CALL(expect("今日は良い天気です", 6, "今日は|良い天|気です"));
	CHECK_CALL(expect("あいうえお。かきくけ", 10, "あいうえ|お。かきく|け"));
	CHECK_CALL(expect("「あいうえ」と言った", 10, "「あいう|え」と言っ|た"));
	CHECK_CALL(expect("あいうえ「かき」", 10, "あいうえ|「かき」"));
	CHECK_CALL(expect("あいうえっか", 8, "あいう|えっか"));
	CHECK_CALL(expect("あいうえーか", 8, "あいう|えーか"));
	CHECK_CALL(expect("あいうえ、かき", 8, "あいう|え、かき"));
	static const char *japanese[] = {
		"「おはよう。今日は早いね」と、窓の外を見ながら彼女は言った。",
		"雨が止んだら、駅前の小さな喫茶店（角の店）で待ち合わせよう！",
		"『本当に？』ちょっと待って、もう一度最初から説明してくれる？",
		"ラーメンを食べに行こうか。それともっと静かな所がいい？",
		NULL,
	};
	for (int t = 0; japanese[t]; ++t) {
		for (int width = 8; width <= 40; ++width) {
			CHECK_CALL(expect_kinsoku(japanese[t], (float)width));
		}
	}
	PASS();
}

/* mixed: English words stay whole, CJK breaks between characters */
TEST mixed_scripts(void)
{
	CHECK_CALL(expect("This is 日本語の文章 mixed in.", 12, "This is 日本|語の文章|mixed in."));
	CHECK_CALL(expect("彼はOK、と言った。", 6, "彼は|OK、と|言っ|た。"));   /* not "彼はOK|、..." */
	CHECK_CALL(expect("日本語 and English", 8, "日本語|and|English"));
	PASS();
}

/* backlog layout: the last line takes the rest */
TEST backlog_last_line_takes_the_rest(void)
{
	WrapLayout layout;
	char longer[512] = "";
	for (int i = 0; i < 20; ++i) strcat(longer, "word ");
	wrap_text(longer, 4, measure, NULL, &layout);
	ASSERT_EQ(WRAP_MAX_LINES, layout.count);
	ASSERT_EQ(strlen(longer), (size_t)layout.end[WRAP_MAX_LINES - 1]);
	PASS();
}

/* a line of CJK text takes a few measurements, not one per character */
TEST few_measurements(void)
{
	measured = 0;
	wrapped("あいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよ", 40);
	ASSERT_LT(measured, 20);
	PASS();
}

/* text longer than the fixed buffer */
TEST longer_than_the_buffer(void)
{
	static char huge[20000];
	for (size_t i = 0; i + 1 < sizeof(huge); ++i) huge[i] = (i % 6 == 5) ? ' ' : 'x';
	unsigned short starts[64], ends[64];
	ASSERT_EQ(64, wrap_text_lines(huge, 11, measure, NULL, starts, ends, 64));
	ASSERT_EQ(11, ends[0]);
	PASS();
}

SUITE(wrap)
{
	RUN_TEST(english_as_before);
	RUN_TEST(line_breaks);
	RUN_TEST(long_words_split);
	RUN_TEST(hyphens_and_dashes);
	RUN_TEST(japanese_kinsoku);
	RUN_TEST(mixed_scripts);
	RUN_TEST(backlog_last_line_takes_the_rest);
	RUN_TEST(few_measurements);
	RUN_TEST(longer_than_the_buffer);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(wrap);
	GREATEST_MAIN_END();
}
