import * as fs from "fs"
import { extname, basename, join } from "node:path"
import { parseMd } from "../lib/md-convert.js"
import type { Shortcut } from "../types/shortcut.js"
import { updateShortcutPages } from "./generate-shortcut-tables.js"

const inputPath = "./src/components/deluge_companion/data/shortcuts/"
const outputPath = "./src/components/deluge_companion/data/v4.1.0.json"

function getShortcutMarkdownFiles(dirPath: string): string[] {
  // Returns recursively discovered, sorted markdown files matching shortcut naming rules.
  const entries = fs
    .readdirSync(dirPath, { withFileTypes: true })
    .sort((a, b) => a.name.localeCompare(b.name))

  const files: string[] = []

  for (const entry of entries) {
    const fullPath = join(dirPath, entry.name)

    if (entry.isDirectory()) {
      files.push(...getShortcutMarkdownFiles(fullPath))
      continue
    }

    if (
      entry.isFile() &&
      extname(entry.name) === ".md" &&
      /^\d{2}[-_].+\.md$/.test(entry.name)
    ) {
      files.push(fullPath)
    }
  }

  return files
}

// Returns JSON text formatted for repo-friendly diffs.
function stringifyShortcutData(shortcuts: Shortcut[]) {
  return `${JSON.stringify(shortcuts, null, 2).replace(
    /^(\s*)"(views|firmware)": \[\n((?:\s+\d+,?\n)+)\1\]/gm,
    (_, indent: string, key: string, values: string) => {
      const compactValues = values
        .trim()
        .split("\n")
        .map((line) => line.trim().replace(/,$/, ""))
        .filter(Boolean)
        .join(", ")

      return `${indent}"${key}": [${compactValues}]`
    },
  )}\n`
}

// Regenerates the shortcuts JSON file from markdown sources, then the generated shortcut pages.
// With `check`, nothing is written; returns the generated files that are out of date.
async function regenerateJson({ check = false } = {}): Promise<string[]> {
  const mdFiles = getShortcutMarkdownFiles(inputPath)

  const output = mdFiles.flatMap((filePath) => {
    const mdContent = fs.readFileSync(filePath, "utf-8")
    const filename = basename(filePath)
    const subCapabilityId = filename.replace(/\.md$/, "")
    const shortcuts = parseMd(mdContent, { subCapabilityId })

    return shortcuts.map((shortcut) => {
      if (!shortcut.capabilityParentId) {
        throw new Error(
          `Shortcut file "${filePath}" is missing "capability: ..." metadata at the top of the file.`,
        )
      }

      return shortcut
    })
  })

  const json = stringifyShortcutData(output)
  const jsonIsStale =
    !fs.existsSync(outputPath) || fs.readFileSync(outputPath, "utf-8") !== json
  if (jsonIsStale && !check) fs.writeFileSync(outputPath, json)

  const stalePages = await updateShortcutPages(output, { check })
  if (!check) console.log("DONE.")

  return [...(jsonIsStale ? [outputPath] : []), ...stalePages]
}

const watchMode = process.argv.includes("--watch")
const checkMode = process.argv.includes("--check")

const staleFiles = await regenerateJson({ check: checkMode })

if (checkMode) {
  if (staleFiles.length) {
    console.error(
      [
        "These generated files don't match the Deluge Companion shortcut markdown:",
        ...staleFiles.map((file) => `  - ${file}`),
        "",
        "The shortcut tables and JSON are generated from src/components/deluge_companion/data/shortcuts.",
        "Don't edit the generated tables by hand: change the companion markdown, then run",
        "  pnpm run generate:companion-data",
        "and commit the result.",
      ].join("\n"),
    )
    process.exit(1)
  }
  console.log("Generated shortcut files are up to date.")
}

if (watchMode) {
  console.log("Watching markdown shortcut files for changes...")
  fs.watch(
    inputPath,
    { persistent: true, recursive: true },
    (eventType, filename) => {
      if (!filename || extname(filename) !== ".md") {
        return
      }
      console.log(`[${eventType}] ${filename} -> regenerating JSON`)
      regenerateJson().catch((error) => console.error(error))
    },
  )
}
