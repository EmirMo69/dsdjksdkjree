import { mkdir, stat } from "node:fs/promises";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = dirname(fileURLToPath(import.meta.url));
const targetDir = join(root, "..", "public", "hedgehog");
const models = [
  {
    file: "aureus_v0.12_2026-09-26.ogxf",
    url: "https://hedgehog-bg.com/models/aureus_v0.12_2026-09-26.ogxf",
    minimumBytes: 2_000_000,
  },
];

await mkdir(targetDir, { recursive: true });
for (const model of models) {
  const target = join(targetDir, model.file);
  try {
    const existing = await stat(target);
    if (existing.size >= model.minimumBytes) {
      console.log(`HedgeHog model already present: ${model.file} (${existing.size} bytes)`);
      continue;
    }
  } catch {
    // Download the missing bundled model.
  }

  console.log(`Downloading official HedgeHog model: ${model.file}`);
  const response = await fetch(model.url, { redirect: "follow" });
  if (!response.ok) throw new Error(`Could not download ${model.file}: HTTP ${response.status}`);
  const data = Buffer.from(await response.arrayBuffer());
  if (data.byteLength < model.minimumBytes) {
    throw new Error(`Downloaded model is unexpectedly small: ${data.byteLength} bytes`);
  }
  await (await import("node:fs/promises")).writeFile(target, data);
  console.log(`Bundled ${model.file} (${data.byteLength} bytes)`);
}
