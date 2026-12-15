// Checks the menu hierarchies page against the menus the firmware itself shows.
//
// The firmware's menus are dumped by its host-built tests (tests/unit/instruments/menu_hierarchy_tests.cpp), which open
// the real sound editor in each context and walk each submenu's relevant items as the firmware lists them:
//
//   cmake -B build/tests -S tests -G Ninja && cmake --build build/tests --target InstrumentTests
//   DELUGE_MENU_HIERARCHY_DUMP=/tmp/menus.json build/tests/unit/instruments/InstrumentTests -g MenuHierarchyTests
//   node website/scripts/verify-menu-hierarchies.mjs /tmp/menus.json
//
// The dump has each context's menus merged over the states walked: a sound in each synth mode and oscillator type, and
// each selection the menus show set to each of its values, so an item counts as shown if any of them shows it. Reports items the page lists that the firmware never shows there, items the firmware shows that the page
// lacks, and selection options that differ. Exits non-zero on any difference.
import fs from "node:fs"
import path from "node:path"
import { fileURLToPath } from "node:url"

const websiteRoot = path.resolve(
  path.dirname(fileURLToPath(import.meta.url)),
  "..",
)
const dumpPath = process.argv[2]
if (!dumpPath) {
  console.error("Usage: verify-menu-hierarchies.mjs <firmware menu dump.json>")
  process.exit(2)
}

const firmware = JSON.parse(fs.readFileSync(dumpPath, "utf8"))
const page = JSON.parse(
  fs.readFileSync(
    path.join(websiteRoot, "src/data/generated/menu-hierarchies.json"),
    "utf8",
  ),
)

const key = (name) => (name ?? "").trim().toLowerCase()
const firmwareTrees = firmware.trees

// The firmware item a page item is: by the name its l10n string gives it, or one it's shown by.
const matches = (fwItem, pageLabel) =>
  [fwItem.label, ...(fwItem.names ?? [])].some((n) => key(n) === key(pageLabel))

// Options are made up of the selection's values; a menu's own member items (virtualMember_) are items
const isOption = (node) =>
  node.varName?.startsWith("virtual") &&
  !node.varName.startsWith("virtualMember_")
const differences = []

function compare(treeKey, pathNames, fw, doc) {
  const where = `${treeKey}: ${pathNames.join(" > ")}`
  if (fw.children) {
    const docItems = (doc.children ?? []).filter((c) => !isOption(c))
    for (const child of fw.children) {
      const match = docItems.find((d) => matches(child, d.oled))
      if (match) {
        compare(treeKey, [...pathNames, child.label], child, match)
      } else {
        differences.push(
          `${where}: firmware shows "${child.label}", page lacks it`,
        )
      }
    }
    for (const item of docItems) {
      if (!fw.children.some((c) => matches(c, item.oled))) {
        differences.push(
          `${where}: page lists "${item.oled}" (${item.varName}), firmware never shows it`,
        )
      }
    }
  } else if (fw.options) {
    const docOptions = (doc.children ?? []).filter(isOption).map((c) => c.oled)
    const fwOptions = fw.options
    const missing = fwOptions.filter(
      (o) => !docOptions.some((d) => key(d) === key(o)),
    )
    const extra = docOptions.filter(
      (d) => !fwOptions.some((o) => key(o) === key(d)),
    )
    if (missing.length > 0) {
      differences.push(
        `${where}: page lacks options ${JSON.stringify(missing)}`,
      )
    }
    if (extra.length > 0) {
      differences.push(
        `${where}: page lists options the firmware doesn't offer ${JSON.stringify(extra)}`,
      )
    }
  }
}

for (const [treeKey, fwRoot] of Object.entries(firmwareTrees)) {
  const docRoot = page.trees[treeKey]
  if (!docRoot) {
    differences.push(`${treeKey}: page has no such tree`)
    continue
  }
  compare(treeKey, [fwRoot.label], fwRoot, docRoot)
}

// Differences the dump can't settle, each with why. The host-built firmware has no card, so no sample is loaded, and no
// microphone to calibrate; and some option texts are worked out as they're shown, which the page doesn't attempt.
const KNOWN = [
  {
    pattern:
      /\((?:sample[01](?:RoundRobin|Reverse|Repeat|LoopCrossfade|TimeStretch|PitchSpeed|Start|End)Menu|audioClipSampleMarkerEditorMenuEnd)\), firmware never shows it$/,
    reason: "shown once a sample is loaded, which the tests can't do",
  },
  {
    pattern: /\(micVelocityEnabledMenu\), firmware never shows it$/,
    reason: "shown once the mic is calibrated",
  },
  {
    pattern:
      /(?:Follow > Feedback > Channel|Defaults > Scale > Init Scale|Defaults > Patch cable polarity): page lacks options/,
    reason:
      "options the firmware works out as it shows them, which the page leaves out",
  },
  {
    pattern:
      /Allow Insecure Develop Sysex Messages: page (?:lacks|lists) options/,
    reason: "the firmware shows On with the device's key",
  },
]

const known = differences.filter((d) => KNOWN.some((k) => k.pattern.test(d)))
const unexpected = differences.filter((d) => !known.includes(d))
if (known.length > 0) {
  console.log(`${known.length} known difference(s), not counted:`)
  for (const { reason, pattern } of KNOWN) {
    const count = known.filter((d) => pattern.test(d)).length
    if (count > 0) {
      console.log(`  ${count} ${reason}`)
    }
  }
}
if (unexpected.length > 0) {
  console.log(unexpected.join("\n"))
  console.log(
    `\n${unexpected.length} difference(s) between the page and the firmware's menus.`,
  )
  process.exit(1)
}
console.log("The menu hierarchies page matches the firmware's menus.")
