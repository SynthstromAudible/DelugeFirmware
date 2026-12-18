Compressor controls.

Mode chooses between the single-band compressor and DOTT, a 3-band upward and downward compressor. The settings
shown are those of the compressor in use. Only one of them runs at a time, and either is off while Threshold is at 0.

## Signal path

The two compressors sit at different points in the chain. DOTT's thresholds are absolute levels, so it runs before
the volume: turning a track down doesn't change how hard DOTT works. The single-band compressor runs after the volume
and compensates for it.

```mermaid
flowchart LR
    subgraph Sound["Synth / kit row"]
        direction LR
        S1["Voices"] --> S2["Decimation & bitcrush"] --> S3["Mod FX, EQ & delay"] --> S4["Stutter"]
        S4 --> S5["DOTT"] --> S6["Reverb send & volume"] --> S7["Single-band compressor"]
    end
    subgraph Clip["Kit / audio track"]
        direction LR
        C1["Track input"] --> C2["Filters, decimation, bitcrush, mod FX, EQ & delay"] --> C3["Stutter"]
        C3 --> C4(["Recording tap"]) --> C5["DOTT"] --> C6["Reverb send, pan & volume"] --> C7["Single-band compressor"]
    end
    subgraph Song["Song"]
        direction LR
        M1["Mix of all tracks, with the reverb"] --> M2["Filters, decimation, bitcrush & stutter"] --> M3["Pan"]
        M3 --> M4["DOTT"] --> M5["Master compressor & song volume"]
    end
    S7 --> M1
    C7 --> M1
```

A kit row's sound goes through its kit's chain afterwards, so a kit row and its kit can each have a compressor. When
recording a track (resampling it, or a track recording its own output), the audio is taken before either compressor.

In the song, the master compressor always applies the song volume: with DOTT on, it does only that.
