from dmui.dsl import Menu, Submenu

mode = Menu(
    "audio_compressor::Mode",
    "compMode",
    ["{name}", "{title}"],
    "compressor/mode.md",
    name="STRING_FOR_MODE",
)

threshold = Menu(
    "audio_compressor::CompParam",
    "threshold",
    ["{name}", "{title}", "params::UNPATCHED_COMPRESSOR_THRESHOLD", "BAR"],
    "compressor/threshold.md",
    name="STRING_FOR_THRESHOLD",
    title="STRING_FOR_COMP_THRESHOLD_MENU_TITLE",
)

attack = Menu(
    "audio_compressor::Attack",
    "compAttack",
    ["{name}", "{title}"],
    "compressor/attack.md",
    name="STRING_FOR_ATTACK",
)

release = Menu(
    "audio_compressor::Release",
    "compRelease",
    ["{name}", "{title}"],
    "compressor/release.md",
    name="STRING_FOR_RELEASE",
)

ratio = Menu(
    "audio_compressor::Ratio",
    "compRatio",
    ["{name}", "{title}"],
    "compressor/ratio.md",
    name="STRING_FOR_RATIO",
)

hpf = Menu(
    "audio_compressor::SideHPF",
    "compHPF",
    ["{name}", "{title}"],
    "compressor/hpf.md",
    name="STRING_FOR_HPF",
)

blend = Menu(
    "audio_compressor::Blend",
    "compBlend",
    ["{name}", "{title}"],
    "compressor/blend.md",
    name="STRING_FOR_BLEND",
)

# DOTT, the multiband compressor. Its items are only shown in DOTT mode, and the single-band ones above only in
# single-band mode.


def dott(clazz, var, doc, name):
    return Menu(
        f"audio_compressor::dott::{clazz}",
        var,
        ["{name}", "{title}"],
        f"compressor/dott/{doc}.md",
        name=name,
    )


dott_items = [
    dott("Ratio", "dottRatio", "ratio", "STRING_FOR_RATIO"),
    dott("Blend", "dottBlend", "blend", "STRING_FOR_BLEND"),
    dott("Attack", "dottAttack", "attack", "STRING_FOR_ATTACK"),
    dott("Release", "dottRelease", "release", "STRING_FOR_RELEASE"),
    dott("Character", "dottCharacter", "character", "STRING_FOR_COMPRESSOR_CHARACTER"),
    dott("Vibe", "dottVibe", "vibe", "STRING_FOR_COMPRESSOR_VIBE"),
    dott("UpDownSkew", "dottSkew", "skew", "STRING_FOR_COMPRESSOR_UP_DOWN_SKEW"),
    dott(
        "OutputGain",
        "dottOutputGain",
        "output_gain",
        "STRING_FOR_COMPRESSOR_OUTPUT_GAIN",
    ),
    dott(
        "CrossoverType",
        "dottCrossoverType",
        "crossover_type",
        "STRING_FOR_COMPRESSOR_CROSSOVER_TYPE",
    ),
    dott("SoftClip", "dottSoftClip", "soft_clip", "STRING_FOR_COMPRESSOR_SOFT_CLIP"),
    dott(
        "LowCrossover",
        "dottLowCrossover",
        "low_crossover",
        "STRING_FOR_COMPRESSOR_LOW_CROSSOVER",
    ),
    dott(
        "HighCrossover",
        "dottHighCrossover",
        "high_crossover",
        "STRING_FOR_COMPRESSOR_HIGH_CROSSOVER",
    ),
]

for index, band in enumerate(["LOW", "MID", "HIGH"]):
    dott_items += [
        dott(
            f"BandThreshold<{index}>",
            f"dott{band.title()}Threshold",
            "band_threshold",
            f"STRING_FOR_COMPRESSOR_{band}_THRESHOLD",
        ),
        dott(
            f"BandRatio<{index}>",
            f"dott{band.title()}Ratio",
            "band_ratio",
            f"STRING_FOR_COMPRESSOR_{band}_RATIO",
        ),
        dott(
            f"BandBandwidth<{index}>",
            f"dott{band.title()}Bandwidth",
            "band_bandwidth",
            f"STRING_FOR_COMPRESSOR_{band}_BANDWIDTH",
        ),
        dott(
            f"BandLevel<{index}>",
            f"dott{band.title()}Level",
            "band_level",
            f"STRING_FOR_COMPRESSOR_{band}_LEVEL",
        ),
    ]

menu = Submenu(
    "submenu::CompressorHorizontalMenu",
    "audioCompMenu",
    ["{name}", "%%CHILDREN%%"],
    "compressor/index.md",
    [mode, threshold, ratio, blend, attack, release, hpf] + dott_items,
    name="STRING_FOR_COMMUNITY_FEATURE_MASTER_COMPRESSOR",
)
