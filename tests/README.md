# Tests

`make -C tests` builds every C unit test (`tests/test_*.c`, with [greatest](../third_party/greatest/))
into `build/tests/` with the host `cc` and runs them; `make -C tests test_thumb` builds and runs one
(then `build/tests/test_thumb -v`, or `-t NAME` for a single test). `make -C tests python` runs the
Python tests (`unittest`; several need Pillow). A new `tests/test_<name>.c`
is picked up by itself and links `source/<name>.c` if that exists (otherwise add a
`SOURCES_test_<name>` line to `tests/Makefile`); it includes `greatest.h` and ends with
`GREATEST_MAIN_DEFS()` and a `main` around `GREATEST_MAIN_BEGIN()` / `RUN_SUITE` / `GREATEST_MAIN_END()`.
Some tests also take real files (saves, a game folder: see each file's first comment). The tools that
need game files (`test_kirikiri_bridge`, `test_kirikiri_share`, `test_onscripter_bridge`,
`test_wav_adpcm`, `test_audio_feed.sh`, `check_scripts.c`, `walk_story.c`) are built by hand.
