"""The song-preview gate: the prefix channel against the file read.

Reads the fixture card's song artwork through the REAL song preview port over the prefix channel, and holds every song
to the same file decoded synchronously, inline, in the same process. The channel has no switch, so there is no second build to
compare against: the reference decode stands in for one.

What the run checks (tests/integration/scenarios/song_preview_ab_scenario.cpp writes the lines):
  SP-CASE   one per song: whether the port answered pads or an error, the `Error` it put on screen, and a CRC of the
            pads. Held to SP-REFERENCE and to its absolute expectation.

            The OUTCOME is compared, not just the image, and that is the point rather than a detail: an unreadable
            song, a song with no artwork and a preview that falls past the read window all draw an IDENTICAL blank
            screen. A gate comparing only pixels would pass while one backing showed the user an error popup and the
            other silently showed nothing.
  SP-EJECT  the card-swap property: a prefix is read and left uncollected, the card is ejected, a DIFFERENT song is put
            at the same path, and the preview is asked for again. Held to a reference decode of the file now at that
            path, which holds no card-derived state to go stale. The scenario ALSO asserts the post-swap artwork
            absolutely, against the known second image: an inequality check ("not the first image") passes when both
            reads fail.
  SP-WINDOW the ONE song the browser must NOT draw as the file read does: its `preview` sits past
            `kSongPreviewWindow`. The reference walks the whole document and renders it; the prefix channel runs out
            of bytes and the port answers dark pads, with no error. Both halves are asserted absolutely.
  SP-REFERENCE
            one per song, beside its SP-CASE: the same file decoded synchronously, inline. The run requires the
            port's answer, error and image CRC to equal it; for the read-window song the reference must render the
            late artwork instead. Not diffed.
  SP-DEFER / SP-SUMMARY / SP-SWAP-SUMMARY
            how many times each song's preview deferred, and the swap's outcome. Read, not compared.
  SP-TIER  no synchronous browser directory operation on the interaction tier after boot.
  SP-PREVIEW-STALL
            a song preview whose prefix read is held far past the port's bound gives up with the card error, answers
            blank, and answers nothing after it.
  SP-OPEN-SCROLL
            the preview the opening browser waits on: the take in the tick of the request answers nothing, and the
            answer, once the read lands, carries every row of the preview.
  SP-DX     one DX7 bank picked in the DX browser, read through the prefix channel and parsed. The run requires the
            fixture's 32 patches and first patch name, with the menu landed on the cartridge page.
  SP-DX-STALL
            the same bank with its read held far past the load's stall bound: Select gives up with the read-error
            popup, clears the load's flag and leaves the browser open.

DELUGE_SONG_CORPUS, a directory of real .XML songs, is optional: with it set, the fixture also stages up to 16 of them
as extra cases, which is the only part of this gate that sees documents nobody here wrote. Without it the synthetic
cases still run and the gate still gates.

Gate song-preview-ab:
    the Rust prefix channel must draw the SAME song artwork, and report the SAME decode outcome and error, as the same
    file decoded synchronously, inline (SP-REFERENCE, in the same process) -- which is not the same requirement, because
    an unreadable song, a song with no artwork and a preview past the read window all draw an identical blank screen,
    and the two backings once disagreed about exactly that in silence (the file path called displayError, the prefix
    path published a failed read as an empty prefix it could not tell from an empty file). Also pins that the port's own
    take() is what finishes a deferred preview, since the scenario requests each song once and then drives only take(); that a preview read from one card is refused after an ejection, with the
    post-swap artwork asserted absolutely against the known second image and against a reference decode of the swapped
    file; and that a song whose preview falls past kSongPreviewWindow answers dark pads with no error, while its reference
    renders it. SP-TIER requires no synchronous browser directory operation on the
    interaction tier after boot. SP-DX loads one DX7 bank through the prefix channel and requires it to parse to 32
    patches and the fixture's first patch name, with the load finished and the menu landed on the cartridge page.
    SP-PREVIEW-STALL holds a preview's prefix read far past the port's bound and requires the card error, a blank
    image and nothing answered after it. SP-OPEN-SCROLL requires the take made in the tick of the request to answer
    nothing and the landed answer to carry every row of the preview. SP-DX-STALL holds the bank's
    read the same way and requires Select to give up once, with the load's flag cleared and the browser still open.
"""

# A floor on the case count, so a future edit that shrinks the fixture cannot keep printing PASS over a comparison that
# no longer covers the shapes this gate was built for. Counts the SYNTHETIC cases only: the corpus is the maintainer's
# and may legitimately be absent. Bump it deliberately when cases are added; never lower it to make a run go green.
MIN_CASES = 6

SYNTHETIC_KINDS = ("render", "json", "noprev", "missing", "corrupt", "empty")
SUMMARY = (
    "SP-SUMMARY ",
    "SP-DEFER ",
    "SP-WINDOW ",
    "SP-SWAP-SUMMARY ",
    "SP-PREVIEW-STALL ",
    "SP-OPEN-SCROLL ",
)
STAGES = (
    "SP-DX",
    "SP-TIER",
)


def check(gate, run):
    if not run.has("SP-SUMMARY "):
        gate.fail("no SP-SUMMARY line; the scenario did not reach its summary")
        return

    if not run.has("SP-OPEN-SCROLL "):
        gate.fail(
            "no SP-OPEN-SCROLL line; the opening browser's preview was not checked"
        )
        return

    cases = len(run.starting("SP-CASE "))
    synthetic = len(run.starting(*(f"SP-CASE {kind} " for kind in SYNTHETIC_KINDS)))
    if synthetic < MIN_CASES:
        gate.fail(
            f"only {synthetic} synthetic case(s) ran, fewer than the {MIN_CASES} this gate requires; kCases was shrunk"
        )
        return

    # Every song drawn has its reference beside it: each SP-CASE, the read-window song and the swapped song.
    references = len(run.starting("SP-REFERENCE "))
    if references != cases + 2:
        gate.fail(
            f"{references} reference decode(s) for {cases} case(s), the read-window song and the swap; "
            f"wanted {cases + 2}"
        )
        return

    gate.say(
        f"PASS — the prefix channel drew all {cases} song(s) as the file read does, agreed on every outcome, held "
        "across a card swap, and parsed the DX7 bank"
    )
    for line in run.starting(*SUMMARY):
        gate.say(line)
    for line in run.starting(*STAGES):
        gate.say(" run     " + line)
