# STEINS;GATE (Steam) to 3DVN

`import_steinsgate.py` converts your own copy of the Steam STEINS;GATE (2016) into a 3DVN
game folder. Nothing from the game is in this repository; the converter reads the game's
archives when it runs.

```sh
python3 tools/import_steinsgate.py --steam "~/.local/share/Steam/steamapps/common/STEINS;GATE" \
    --patch SGPatch-v2.2.0-Setup.zip --all --out steinsgate
python3 tools/make_pack.py steinsgate steinsgate.3vp             # one file for the games folder
python3 tools/fetch_covers.py GAMES_DIR --id steinsgate=v2002     # its cover from VNDB
```

`--patch` takes Committee of Zero's Steam patch (the zip as downloaded, or its `enscript.mpk`)
for their English script; without it the game's official English is used. `--all` converts the
whole game (176 scenes, 30742 lines, about 3.5 GB); `--chapters N` stops after chapter N;
`--scenes SG01_01,...` puts the scenes given into one `main.3vs`, for looking at one scene.

## What it makes

- `main.3vs` starts the story; `s/SGcc_nn.3vs` is one scene each, ending in where the story
  goes on (`script s/...`), as the game's own MAIN00 script plays them (`FLOW` in the converter).
- The six endings, in `endings.txt`: Suzuha (chapter 6), Faris (7), Ruka (8), Mayuri and
  Kurisu (10) and the True ending (11).
- Backgrounds and event pictures, characters with their faces and talking mouths, voices,
  music and sounds, the game's text box and name plate, the TIPS as the glossary, the phone
  (its own pictures, mails with attachments, the @channel pages, the date plate).

## The player's choices: the phone

STEINS;GATE has no choice menus: the player decides with Okabe's phone during "trigger
windows", a few lines in which the scene jumps away as soon as the phone was used. The game's
program (not its scripts) sets a flag for what the player did; the converter finds each window
(`TRIGGERS`) and asks after the window's lines instead:

| In the game | In 3DVN |
|---|---|
| a call comes in (flag 2607): answer or not | `phonecall` |
| send a mail or D-mail (2615) | `dmail` with the game's own message |
| make a call (2614), e.g. the PhoneWave | a menu: make the call or leave the phone |
| open a new mail in time (2606) | the phone's own state: `phonemail ... read VAR` |

A window that only goes round again until the player acts (the prologue's call) is played as
done. The two sides of each decision are put in `if ... else ... end` after the window.

Between scenes, the story goes where a scene tells MAIN00 (`ScrWork[1023]`, `sg_next`), or
where the phone's state says: MAIN00 looks at whether Kurisu's mails were read or replied to.

Mail threads: at each chapter's start MAIN00 puts up to five threads in the phone's slots
(`CHAPTER_SLOTS`), each starting from its first mail; the player replies with the highlighted
words, and the answer comes at the next checkpoint. Kurisu's thread goes on from chapter to
chapter only if her last mail was opened.

### Playing the endings

As [Kiri Kiri Basara's STEINS;GATE 100% Guide](https://www.kirikiribasara.com/2025/01/09/steinsgate-100-guide/)
(the one Committee of Zero links) describes, and the converter follows the game's own data:

- Chapter 6, end: not sending the D-mail gives Suzuha's ending; send it to go on.
- Chapter 7, end: not sending the D-mail gives Faris's ending.
- Chapter 8, end: not calling the PhoneWave gives Ruka's ending.
- Chapter 10: Mayuri's ending. The first playthrough always ends here: Kurisu's mails
  (her route) only start on a playthrough after Mayuri's ending was seen (`KURISU_OPENS`).
- Kurisu's ending and the True ending: answer Kurisu's mails as a walkthrough says (mails
  297, 301, 304, 308, 316 and 324 in chapter 4, then open mail 334; 335 in 5; 341, 344 and
  354 in 7; 381 in 9; open each of her answers). In chapter 10 mail 386 left unanswered gives
  her ending, answered the True ending. The reply words each mail takes are in the converted
  scripts' `mr<mail>` conditions.

## Testing

`tests/walk_story.c` plays the converted game many times in the script VM with random choices
and phone actions and reports script errors, missing files and the endings reached; with
`WALK_PREFER` / `WALK_AVOID` / `WALK_SET` / `WALK_READ` it plays as a guide says (see the file).

```sh
cc -O2 -Isource tests/walk_story.c source/gs.c source/wrap.c source/unibreak_impl.c -o /tmp/walk_story
/tmp/walk_story steinsgate 300                                   # at random
WALK_READ=1 WALK_SET='*=1' WALK_AVOID="Leave the phone" \
WALK_PREFER="$(cat kurisu-replies.txt)" \
    /tmp/walk_story steinsgate 1                                 # the True ending
```

`kurisu-replies.txt` holds the reply words along Kurisu's chain, comma-separated: for each
mail named under the endings above, the word its `mr<mail> ==` condition in the converted
scripts leads on with (and mail 386's).

Against a playthrough video: `sg_video_match.py` finds every voiced line in the video's audio
(each scene by its longest voice clips, then its lines in order), and `sg_video_frames.py`
puts the video's frame next to the same moment composed from the conversion's pictures for
each change of what is shown, sorted by how different they are.

```sh
yt-dlp -f worstaudio -o part1.m4a https://www.youtube.com/watch?v=V-JoOuoNU1M
python3 tools/sg_video_match.py steinsgate part1.m4a --out lines.tsv
python3 tools/sg_video_frames.py steinsgate lines.tsv --video part1.m4a=V-JoOuoNU1M --out cmp
```

Players who read fast cut most voices short, so only some lines are found by their voices
(about 60-70% in the LLAMP longplay's chapters 1-6, a few percent in DEMI-FIEND's later
parts). `sg_video_align.py` places each scene by its sure voice lines and then follows it by
the pictures: every screen of the scene (what is shown at each text line) is found in the
video in order, and those the video never shows come out worst. Both tools draw the camera
views and the characters' order as the engine does. The voice matches are tied to the scene
by voice name, so a match file made from an older conversion still places them. Screens still
far off are looked for again at 10 frames a second around their place (`--fine`; report.tsv's
last column): a screen the player clicked past within a second is found there.

```sh
yt-dlp -f 'bv*[height<=240]' -o 'videos/%(id)s.%(ext)s' https://www.youtube.com/watch?v=4QK6xfRXWnM
python3 tools/sg_video_align.py steinsgate lines.tsv --videos videos --out align
```

Playthroughs used: LLAMP's "No Commentary Longplay" (5 parts: chapters 0-8, the True route's
choices) and DEMI-FIEND's "STEINS;GATE (VN)" parts 28-50 (chapter 6 to the True ending, with
the Suzuha, Faris and Ruka endings).

`tools/sg_flow.py` disassembles a script with its expressions written out (`MAIN00`, a scene),
which is how the flow, the windows and the threads above were found.

## Not converted

- The game's movies (Bink 2): the opening and ending videos are left out.
- The phone's address book, web browser beyond the @channel pages, and its settings
  (ringtones, wallpapers) are not interactive; the achievements are not kept.
- Camera pans and zooms of a picture shown alone are animated (camera bg); those of a
  picture under or over another are shown at their end. Some screen effects (shakes,
  lightning) are simpler than the game's.
- Masked wipes (a buffer in mode 15 fading through mask.mpk's picture) are "bg ... rule"
  wipes through the same mask (rule/maskNN.png) with the game's frames and soft edge; the
  wipes of the cut macros (1142-1145) are still cross-fades.
- Sound effects play across lines (effects_across_lines) until they end or the script stops
  them; the next line stops the voice. Loops play on as in the game.
