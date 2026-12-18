How DOTT splits the signal into its three bands, ordered by CPU cost:

- **AP 6dB**: gentle 6dB/octave crossover, the cheapest. Bands add back up to the original.
- **Quirky**, **Twisted**, **Weird**, **Twist3**: allpass crossovers with overlapping bands and phase effects, for
  their sound. Twisted and Twist3 are modulated by the top half of Vibe.
- **LR2 Fast**, **LR2**: 12dB/octave Linkwitz-Riley crossovers. The full one aligns the low band's phase.
- **LR4 Fast**, **LR4**: 24dB/octave Linkwitz-Riley crossovers. The full one aligns the low band's phase.
- **Inverted**: AP 6dB with the low and high bands swapped, so each is compressed with the other's settings.
