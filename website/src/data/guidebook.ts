/**
 * The firmware version the Guidebook is up to date with. Bump this when the book has been
 * checked against a new release; the guidebook home page and every page's banner use it.
 */
export const GUIDEBOOK_FIRMWARE = "c1.4"

/** Banner shown on every guidebook page that doesn't set its own `banner` in frontmatter. */
export const GUIDEBOOK_BANNER = `Based on the Deluge Manual – Amadeus Edition by Synthdawg. Updated for community firmware ${GUIDEBOOK_FIRMWARE}.`
