// A smoke test for an app's built UI (ui/dist/index.html): it opens in Chromium outside the plugin, draws,
// and throws no errors. Run from the app's ui folder, after `npm run build`:
//
//     node ../libs/dark-common/tools/ui-smoke.mjs dist/index.html "Dark Pride" [screenshot.png]
//
// Needs Playwright with its Chromium (CI: npx -y playwright@1 install --with-deps chromium).
// Exit code 0 = fine, 1 = something is wrong (the reasons are printed).

import { pathToFileURL } from "node:url";
import { resolve } from "node:path";
import { createRequire } from "node:module";

const [file, expectedTitle, screenshot] = process.argv.slice(2);
if (!file || !expectedTitle) {
  console.error("usage: ui-smoke.mjs <dist/index.html> <expected title> [screenshot.png]");
  process.exit(2);
}

// Playwright from the app's node_modules, or one installed globally (NODE_PATH).
const require = createRequire(resolve("package.json"));
const { chromium } = require("playwright");

const problems = [];
const browser = await chromium.launch();

for (const [width, height] of [[1280, 800], [980, 700]]) {
  const page = await browser.newPage({ viewport: { width, height } });
  page.on("pageerror", (e) => problems.push(`${width}px: page error: ${e.message}`));
  page.on("console", (m) => { if (m.type() === "error") problems.push(`${width}px: console error: ${m.text()}`); });

  await page.goto(pathToFileURL(resolve(file)).href);
  await page.waitForTimeout(1000);

  const title = await page.title();
  if (title !== expectedTitle)
    problems.push(`${width}px: the title is "${title}", expected "${expectedTitle}"`);

  const drawn = await page.evaluate(() => {
    const root = document.getElementById("root") ?? document.body;
    const box = root.getBoundingClientRect();
    return {
      elements: root.querySelectorAll("*").length,
      buttons: root.querySelectorAll("button, [role=button], input, select").length,
      width: box.width,
      height: box.height,
      overflowX: document.documentElement.scrollWidth - window.innerWidth,
    };
  });

  if (drawn.elements < 20) problems.push(`${width}px: only ${drawn.elements} elements drawn`);
  if (drawn.buttons < 3) problems.push(`${width}px: only ${drawn.buttons} controls`);
  if (drawn.width < 100 || drawn.height < 100) problems.push(`${width}px: the UI is ${drawn.width}x${drawn.height}`);

  // The fonts and pictures are inlined (a single file): nothing should be missing.
  const broken = await page.evaluate(() =>
    [...document.images].filter((img) => img.complete && img.naturalWidth === 0).map((img) => img.src.slice(0, 60)));
  for (const src of broken) problems.push(`${width}px: an image did not load: ${src}`);

  if (screenshot && width === 1280)
    await page.screenshot({ path: screenshot });

  console.log(`${width}x${height}: ${drawn.elements} elements, ${drawn.buttons} controls`);
  await page.close();
}

await browser.close();

if (problems.length) {
  console.error(problems.join("\n"));
  process.exit(1);
}
console.log("UI smoke test passed.");
