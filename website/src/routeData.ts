import { defineRouteMiddleware } from "@astrojs/starlight/route-data"
import { GUIDEBOOK_BANNER } from "./data/guidebook"

// Give every guidebook page the shared banner, so the version lives in one place
// (src/data/guidebook.ts). A page can still set its own `banner` in frontmatter.
export const onRequest = defineRouteMiddleware((context) => {
  const { entry } = context.locals.starlightRoute
  const inGuidebook =
    entry.id === "guidebook" || entry.id.startsWith("guidebook/")
  if (inGuidebook && !entry.data.banner) {
    entry.data.banner = { content: GUIDEBOOK_BANNER }
  }
})
