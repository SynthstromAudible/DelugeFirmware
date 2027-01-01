from dmui.dsl import Menu

from . import round_robin

_available_txt = 'Oscillator has its type set to <string-for name="STRING_FOR_SAMPLE">SAMPLE</string-for>'

sync = Menu(
    "osc::Sync",
    "oscSyncMenu",
    ["{name}"],
    "oscillator/sync.md",
    name="STRING_FOR_OSCILLATOR_SYNC",
    available_when="Voice is in subtractive or ring-mod mode and oscillator 1 is in a synthesis mode.",
)

noise = Menu(
    "patched_param::IntegerNonFM",
    "noiseMenu",
    ["{name}", "params::LOCAL_NOISE_VOLUME"],
    "oscillator/sync.md",
    name="STRING_FOR_NOISE_LEVEL",
)

byOsc = {}
volumes = []

for i in range(2):
    byOsc[i] = [
        Menu(
            "osc::Type",
            f"osc{i}TypeMenu",
            ["{name}", "{title}", f"{i}"],
            "oscillator/type.md",
            name="STRING_FOR_TYPE",
            title="STRING_FOR_OSC_TYPE_MENU_TITLE",
        ),
        Menu(
            "FileSelector",
            f"deluge::gui::menu_item::file{i}SelectorMenu",
            ["{name}", f"{i}"],
            "oscillator/file_browser.md",
            name="STRING_FOR_FILE_BROWSER",
        ),
        round_robin.build(i),
        Menu(
            "sample::Transpose",
            f"source{i}TransposeMenu",
            ["{name}", "{title}", "params::LOCAL_OSC_A_PITCH_ADJUST", f"{i}"],
            "oscillator/sample/transpose.md",
            name="STRING_FOR_TRANSPOSE",
            title="STRING_FOR_OSC_TRANSPOSE_MENU_TITLE",
        ),
        Menu(
            "osc::source::WaveIndex",
            f"source{i}WaveIndexMenu",
            ["{name}", "{title}", "params::LOCAL_OSC_A_WAVE_INDEX", f"{i}"],
            "oscillator/wave_index.md",
            name="STRING_FOR_WAVE_INDEX",
            title="STRING_FOR_OSC_WAVE_IND_MENU_TITLE",
            available_when="Oscillator must be in wavetable mode",
        ),
        Menu(
            "osc::PulseWidth",
            f"osc{i}PulseWidthMenu",
            ["{name}", "{title}", "params::LOCAL_OSC_A_PHASE_WIDTH", f"{i}"],
            "oscillator/pulse_width.md",
            name="STRING_FOR_PULSE_WIDTH",
            title="STRING_FOR_OSC_P_WIDTH_MENU_TITLE",
            available_when="Voice is in subtractive or ring-mod mode and oscillator is not in a sample or input monitoring mode",
        ),
        Menu(
            "osc::source::Feedback",
            f"source{i}FeedbackMenu",
            ["{name}", "{title}", "params::LOCAL_CARRIER_0_FEEDBACK", f"{i}"],
            "oscillator/feedback.md",
            name="STRING_FOR_FEEDBACK",
            title="STRING_FOR_CARRIER_FEED_MENU_TITLE",
            available_when='Oscillator type must be <string-for name="STRING_FOR_FM">FM</string-for>',
        ),
        Menu(
            "osc::RetriggerPhase",
            f"osc{i}PhaseMenu",
            ["{name}", "{title}", f"{i}", "false"],
            "oscillator/retrigger_phase.md",
            name="STRING_FOR_RETRIGGER_PHASE",
            title="STRING_FOR_OSC_R_PHASE_MENU_TITLE",
            available_when="Voice is in FM mode, or the oscillator is not in sample mode",
        ),
        Menu(
            "sample::Reverse",
            f"sample{i}ReverseMenu",
            ["{name}", "{title}", f"{i}"],
            "oscillator/sample/reverse.md",
            name="STRING_FOR_REVERSE",
            title="STRING_FOR_SAMP_REVERSE_MENU_TITLE",
            available_when=_available_txt,
        ),
        Menu(
            "sample::Repeat",
            f"sample{i}RepeatMenu",
            ["{name}", "{title}", f"{i}"],
            "oscillator/sample/repeat.md",
            name="STRING_FOR_REPEAT_MODE",
            title="STRING_FOR_SAMP_REPEAT_MENU_TITLE",
            available_when=_available_txt,
        ),
        Menu(
            "sample::LoopCrossfade",
            f"sample{i}LoopCrossfadeMenu",
            ["{name}", "{title}", f"{i}"],
            "oscillator/sample/loop_crossfade.md",
            name="STRING_FOR_LOOP_CROSSFADE",
            title="STRING_FOR_SAMP_LOOP_XFADE_MENU_TITLE",
            available_when=_available_txt,
        ),
        Menu(
            "sample::TimeStretch",
            f"sample{i}TimeStretchMenu",
            ["{name}", "{title}", f"{i}"],
            "oscillator/sample/timestretch.md",
            name="STRING_FOR_SPEED",
            title="STRING_FOR_SAMP_SPEED_MENU_TITLE",
            available_when=_available_txt,
        ),
        Menu(
            "sample::PitchSpeed",
            f"sample{i}PitchSpeedMenu",
            ["{name}", f"{i}"],
            "oscillator/sample/pitch_speed.md",
            available_when=_available_txt,
            name="STRING_FOR_PITCH_SPEED",
        ),
        Menu(
            "sample::Interpolation",
            f"sample{i}InterpolationMenu",
            ["{name}", "{title}", f"{i}"],
            "oscillator/sample/interpolation.md",
            name="STRING_FOR_INTERPOLATION",
            title="STRING_FOR_SAMP_INTERP_MENU_TITLE",
            available_when="Only when a sample is loaded or monitoring an input",
        ),
        Menu(
            "sample::Start",
            f"sample{i}StartMenu",
            ["{name}", f"{i}"],
            "oscillator/sample/start_point.md",
            name="STRING_FOR_START_POINT",
            available_when=_available_txt,
        ),
        Menu(
            "sample::End",
            f"sample{i}EndMenu",
            ["{name}", f"{i}"],
            "oscillator/sample/end_point.md",
            name="STRING_FOR_END_POINT",
            available_when=_available_txt,
        ),
    ]

    # KEOS synth mode (src/dsp/keos): its params live in the OSC 1 menu the way PHYSICAL mode's do — no separate
    # menu. IntegerKeos::isRelevant gates each item to KEOS, so they're hidden in every other mode. (KEOS has a
    # single oscillator: osc 2 / the FM pair were cut for CPU, so OSC 2 carries no KEOS items.)
    if i == 0:
        byOsc[i] += [
            Menu(
                "patched_param::IntegerKeos",
                "keosShapeAMenu",
                ["{name}", "params::LOCAL_KEOS_SHAPE_A"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_SHAPE_A",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosOctaveMenu",
                ["{name}", "params::LOCAL_KEOS_OCTAVE"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_OCTAVE",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosLevelAMenu",
                ["{name}", "params::LOCAL_KEOS_LEVEL_A"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_LEVEL_A",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosFoldAMenu",
                ["{name}", "params::LOCAL_KEOS_FOLD_A"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_FOLD_A",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosDriveAMenu",
                ["{name}", "params::LOCAL_KEOS_DRIVE_A"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_DRIVE_A",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosSubLevelMenu",
                ["{name}", "params::LOCAL_KEOS_SUB_LEVEL"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_SUB_LEVEL",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosSubOctaveMenu",
                ["{name}", "params::LOCAL_KEOS_SUB_OCTAVE"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_SUB_OCTAVE",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosSubShapeMenu",
                ["{name}", "params::LOCAL_KEOS_SUB_SHAPE"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_SUB_SHAPE",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosAirAmountMenu",
                ["{name}", "params::LOCAL_KEOS_AIR_AMOUNT"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_AIR_AMOUNT",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosAirToneMenu",
                ["{name}", "params::LOCAL_KEOS_AIR_TONE"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_AIR_TONE",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosFilterTypeMenu",
                ["{name}", "params::LOCAL_KEOS_FILTER_TYPE"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_FILTER_TYPE",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosCutoffMenu",
                ["{name}", "params::LOCAL_KEOS_CUTOFF"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_CUTOFF",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosResonanceMenu",
                ["{name}", "params::LOCAL_KEOS_RESONANCE"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_RESONANCE",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosWidthMenu",
                ["{name}", "params::LOCAL_KEOS_WIDTH"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_WIDTH",
                available_when="Synth mode is KEOS",
            ),
            Menu(
                "patched_param::IntegerKeos",
                "keosKeyFollowMenu",
                ["{name}", "params::LOCAL_KEOS_KEY_FOLLOW"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_KEY_FOLLOW",
                available_when="Synth mode is KEOS",
            ),
            # The fast peak limiter's ceiling — a GLOBAL param (the limiter runs after the voices sum), but it's a
            # KEOS-mode control, so it lives here with the rest: 0 bypasses, -1..-25 dBFS above that
            Menu(
                "patched_param::IntegerKeos",
                "keosLimiterMenu",
                ["{name}", "params::GLOBAL_KEOS_LIMITER"],
                None,
                name="STRING_FOR_PARAM_GLOBAL_KEOS_LIMITER",
                available_when="Synth mode is KEOS",
            ),
            # The per-sound chorus's depth — also a GLOBAL param (it runs after the voices sum, before the limiter):
            # 0 bypasses, above that the wet rises to 0.30; off by default so existing patches render unchanged
            Menu(
                "patched_param::IntegerKeos",
                "keosChorusMenu",
                ["{name}", "params::GLOBAL_KEOS_CHORUS"],
                None,
                name="STRING_FOR_PARAM_GLOBAL_KEOS_CHORUS",
                available_when="Synth mode is KEOS",
            ),
            # The per-sound stereo delay — a GLOBAL param running after the limiter: a Haas spread that positions
            # the image. Bipolar like PAN: centre = off, left half delays L, right half delays R, up to 5 ms
            # at the edges; off by default so existing patches render unchanged
            Menu(
                "patched_param::IntegerKeos",
                "keosDelayMenu",
                ["{name}", "params::GLOBAL_KEOS_DELAY"],
                None,
                name="STRING_FOR_PARAM_GLOBAL_KEOS_DELAY",
                available_when="Synth mode is KEOS",
            ),
            # The supersaw: six detuned copies of osc 1's shape ride over the core before the character stage and
            # the sub, so they blend with both oscillators through the same chain. 0 = off (today's exact sound)
            Menu(
                "patched_param::IntegerKeos",
                "keosSupersawMenu",
                ["{name}", "params::LOCAL_KEOS_SUPERSAW"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_SUPERSAW",
                available_when="Synth mode is KEOS",
            ),
            # The supersaw's spread: scales the side saws' detune (tight -> wide) and pans them across the stereo
            # field — the width knob. Only matters once the supersaw is up
            Menu(
                "patched_param::IntegerKeos",
                "keosSpreadMenu",
                ["{name}", "params::LOCAL_KEOS_SPREAD"],
                None,
                name="STRING_FOR_PARAM_LOCAL_KEOS_SPREAD",
                available_when="Synth mode is KEOS",
            ),
        ]

    volumes.append(
        Menu(
            "osc::source::Volume",
            f"source{i}VolumeMenu",
            ["{title}", "params::LOCAL_OSC_A_VOLUME", f"{i}"],
            "oscillator/volume.md",
            title="STRING_FOR_OSC_LEVEL_MENU_TITLE",
            available_when='Oscillator type must not be <string-for name="STRING_FOR_RINGMOD">RINGMOD</string-for>',
        )
    )
