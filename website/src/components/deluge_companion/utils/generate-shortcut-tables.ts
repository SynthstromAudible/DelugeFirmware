import * as fs from "fs"
import * as prettier from "prettier"
import { Action } from "../data/actions.js"
import { Control } from "../data/targets.js"
import { viewsById } from "../data/views.js"
import { firmwaresById } from "../data/firmware.js"
import type { Shortcut, Step, StepOrSubstep } from "../types/shortcut.js"
import { isStep } from "../types/shortcut.js"

// Pages whose shortcut tables are generated from the companion data.
export const generatedShortcutPages = [
  "./src/content/docs/reference/shortcuts.mdx",
  "./src/content/docs/guidebook/appendix/a-quick-reference-commands.mdx",
]

const START_MARKER = "{/* BEGIN GENERATED SHORTCUT TABLES */}"
const END_MARKER = "{/* END GENERATED SHORTCUT TABLES */}"

type Part = { key: string } | { text: string }

// Names understood by the `:key[...]` markdown directive (remark-deluge-key).
const keyNames: Partial<Record<Control, string>> = {
  [Control.RECORD]: "Record",
  [Control.PLAY]: "Play",
  [Control.LOAD]: "Load",
  [Control.SHIFT]: "Shift",
  [Control.BACK]: "Back",
  [Control.SAVE]: "Save",
  [Control.TAP]: "TapTempo",
  [Control.SYNC]: "SyncScaling",
  [Control.LEARN]: "Learn",
  [Control.CLIP]: "Clip",
  [Control.SYNTH]: "Synth",
  [Control.KIT]: "Kit",
  [Control.MIDI]: "MIDI",
  [Control.CV]: "CV",
  [Control.CROSS]: "CrossScreen",
  [Control.ENTIRE]: "AffectEntire",
  [Control.PARAMBUTTON]: "Param",
  [Control.PARAMBUTTON1]: "LevelPan",
  [Control.PARAMBUTTON2]: "CutoffRes",
  [Control.PARAMBUTTON3]: "AttackRelease",
  [Control.PARAMBUTTON4]: "DelayTimeAmount",
  [Control.PARAMBUTTON5]: "SidechainReverb",
  [Control.PARAMBUTTON6]: "ModRateDepth",
  [Control.PARAMBUTTON7]: "StutterCustom1",
  [Control.PARAMBUTTON8]: "Custom23",
  [Control.PERFORMANCE]: "Keyboard",
  [Control.KEY]: "Keyboard",
  [Control.SCALE]: "Scale",
  [Control.TRIPLETSVIEW]: "TripletsView",
  [Control.SONG]: "Song",
  [Control.GRID]: "Pad",
  [Control.GRID_UNLIT]: "Unlit Pad",
  [Control.GRID_LIT]: "Lit Pad",
  [Control.AUDITION]: "Audition Pad",
  [Control.LAUNCH]: "Launch Pad",
  [Control.WAVE_START]: "Wave Start Pad",
  [Control.WAVE_END]: "Wave End Pad",
  [Control.WAVE_LOOP_START]: "Loop Start Pad",
  [Control.WAVE_LOOP_END]: "Loop End Pad",
  [Control.NOTE_PATCH_SOURCE]: "Note Pad",
  [Control.RANDOM_PATCH_SOURCE]: "Random Pad",
  [Control.VELOCITY_PATCH_SOURCE]: "Velocity Pad",
  [Control.NAME]: "Name Pad",
  [Control.OSC_TYPE]: "Osc Type Pad",
  [Control.VOICE_POLYPHONY]: "Polyphony Pad",
  [Control.QWERTY]: "Qwerty Pad",
  [Control.PLAY_DIRECTION]: "Direction Pad",
  [Control.WAVEFORM]: "Waveform Pad",
  [Control.AUTOMATION_INTERPOLATION]: "Interpolation Pad",
  [Control.AUTOMATION_PAD_SELECTION]: "Waveform Pad",
}

const knobNames: Partial<Record<Control, string>> = {
  [Control.X]: "Horizontal",
  [Control.Y]: "Vertical",
  [Control.SELECT]: "Select",
  [Control.TEMPO]: "Tempo",
  [Control.PARAMETER]: "Gold",
  [Control.LOWER_PARAM]: "Lower Gold",
  [Control.UPPER_PARAM]: "Upper Gold",
}

// Controls with no `:key[...]` equivalent are written out as plain text.
const textNames: Partial<Record<Control, string>> = {
  [Control.POWER_SWITCH]: "power switch",
  [Control.EXTERNAL]: "external MIDI control",
  [Control.NONE]: "-",
}

// Returns the parts for one control action (knob turns become "Turn X").
const actionPart = (step: Step, pressAndTurn = false): Part => {
  if (step.action === Action.MENU) {
    return { text: `_${step.label ?? "menu"}_` }
  }

  const knob = knobNames[step.control]
  if (knob) {
    if (pressAndTurn) return { key: `Press Turn ${knob}` }
    return { key: step.action === Action.TURN ? `Turn ${knob}` : knob }
  }

  const key = keyNames[step.control]
  if (key) return { key }

  return { text: textNames[step.control] ?? Control[step.control] }
}

// Returns the parts for a chord, merging hold/press + turn of the same knob into "Press Turn".
const chordParts = (substeps: Step[]): Part[][] => {
  const merged: Part[] = []

  substeps.forEach((substep, index) => {
    const isTurn = substep.action === Action.TURN
    const previous = substeps[index - 1]
    const pressedBefore =
      isTurn &&
      previous &&
      previous.control === substep.control &&
      knobNames[substep.control] &&
      (previous.action === Action.HOLD || previous.action === Action.PRESS)

    if (pressedBefore) {
      merged[merged.length - 1] = actionPart(substep, true)
    } else {
      merged.push(actionPart(substep))
    }
  })

  return [merged]
}

// Renders a shortcut's steps as `:key[...]` sequences, keeping menu / text steps as plain text.
export const renderShortcutSteps = (steps: StepOrSubstep[]): string => {
  const chords: Part[][] = steps.flatMap((step) =>
    isStep(step) ? [[actionPart(step)]] : chordParts(step.substeps),
  )

  const output: string[] = []
  let keyChords: string[] = []

  const flushKeys = () => {
    if (keyChords.length) output.push(`:key[${keyChords.join(" > ")}]`)
    keyChords = []
  }

  chords.forEach((chord, index) => {
    const keys = chord.filter((part): part is { key: string } => "key" in part)
    const texts = chord.filter(
      (part): part is { text: string } => "text" in part,
    )
    const single = steps.length === 1 && isStep(steps[index])

    // A step that doesn't continue the current `:key[...]` sequence needs its own ">" separator.
    if (index > 0 && (!keyChords.length || !keys.length)) {
      flushKeys()
      output.push(">")
    }

    if (keys.length) {
      if (single && (steps[index] as Step).action === Action.HOLD) {
        output.push("Hold")
      }
      keyChords.push(keys.map((part) => part.key).join(" + "))
    }

    if (texts.length) {
      flushKeys()
      output.push(
        (keys.length ? "+ " : "") + texts.map((part) => part.text).join(" + "),
      )
    }
  })

  flushKeys()
  return output.join(" ")
}

const escapeCell = (value: string) =>
  value
    .replace(/\|/g, "\\|")
    .replace(/[{}]/g, (char) => `\\${char}`)
    .replace(/</g, "&lt;")
    .replace(/\s+/g, " ")
    .trim()

const toTitleCase = (value: string) =>
  value
    .toLowerCase()
    .split(/[\s_-]+/)
    .filter(Boolean)
    .map((part) => part[0].toUpperCase() + part.slice(1))
    .join(" ")

const firstParagraph = (shortcut: Shortcut) =>
  (shortcut.paragraphs[0]?.spans ?? [])
    .map((span) =>
      span.steps
        ? renderShortcutSteps(span.steps)
        : escapeCell(span.text ?? ""),
    )
    .join("")
    .trim()

// Renders all shortcuts as markdown tables grouped by capability and sub-capability.
export const renderShortcutTables = (shortcuts: Shortcut[]): string => {
  const sorted = shortcuts
    .map((shortcut, index) => ({ shortcut, index }))
    .sort(
      (a, b) =>
        (a.shortcut.capabilityOrder ?? 99) -
          (b.shortcut.capabilityOrder ?? 99) || a.index - b.index,
    )
    .map(({ shortcut }) => shortcut)

  const lines: string[] = []
  let currentSection = ""
  let currentGroup = ""

  for (const shortcut of sorted) {
    const section = toTitleCase(shortcut.capabilityParentId ?? "Other")
    const group =
      shortcut.subSubCapabilityTitle ?? shortcut.subCapabilityTitle ?? section

    if (section !== currentSection) {
      lines.push("", `## ${section}`)
      currentSection = section
      currentGroup = ""
    }

    if (group !== currentGroup) {
      lines.push(
        "",
        `### ${group}`,
        "",
        "| Action | Shortcut | Context | Firmware | Notes |",
        "| ------ | -------- | ------- | -------- | ----- |",
      )
      currentGroup = group
    }

    const context = shortcut.views.map((view) => viewsById[view].title)
    const firmware = shortcut.firmware.map((id) => firmwaresById[id].title)

    lines.push(
      `| ${[
        escapeCell(shortcut.name),
        renderShortcutSteps(shortcut.steps),
        escapeCell(context.join(", ")),
        escapeCell(firmware.join(", ")),
        firstParagraph(shortcut),
      ].join(" | ")} |`,
    )
  }

  return lines.join("\n").trim()
}

// Regenerates the generated section of each shortcut page. With `check`, nothing is written.
// Returns the pages whose content differs from the freshly generated version.
export const updateShortcutPages = async (
  shortcuts: Shortcut[],
  { check = false }: { check?: boolean } = {},
): Promise<string[]> => {
  const tables = renderShortcutTables(shortcuts)
  const stalePages: string[] = []

  for (const page of generatedShortcutPages) {
    const content = fs.readFileSync(page, "utf-8")
    const start = content.indexOf(START_MARKER)
    const end = content.indexOf(END_MARKER)

    if (start === -1 || end === -1 || end < start) {
      throw new Error(
        `"${page}" must contain the "${START_MARKER}" and "${END_MARKER}" markers.`,
      )
    }

    const updated = await prettier.format(
      content.slice(0, start + START_MARKER.length) +
        "\n\n" +
        tables +
        "\n\n" +
        content.slice(end),
      { ...(await prettier.resolveConfig(page)), filepath: page },
    )

    if (updated !== content) {
      stalePages.push(page)
      if (!check) fs.writeFileSync(page, updated)
    }
  }

  return stalePages
}
