// PNG output uses the project's own WebGL renderer on an isolated canvas.
// Test code never talks to a real application, OS clipboard or HTTP server.
import { readFile } from 'node:fs/promises';

export async function createCapture() {
  const { chromium } = await import('playwright-core');
  const browser = await chromium.launch({
    channel: process.env.STUDIO_CHROME || 'chrome',
    headless: true,
    args: ['--disable-background-networking', '--enable-gpu', '--no-first-run']
  });
  try {
    const page = await browser.newPage({ offline: true });
    const module = await readFile(new URL('../../ui_host_web/web/renderer_webgl2.js', import.meta.url), 'utf8');
    await page.evaluate(async code => {
      const url = URL.createObjectURL(new Blob([code], { type: 'text/javascript' }));
      const { createWebGl2Renderer } = await import(url);
      URL.revokeObjectURL(url);
      const canvas = document.createElement('canvas');
      const renderer = createWebGl2Renderer(canvas);
      function bytes(s) { return Uint8Array.from(atob(s), c => c.charCodeAt(0)); }
      window.render = ({ meta, instances, outlines, images }) => {
        canvas.width = Math.round(meta.width * meta.scale);
        canvas.height = Math.round(meta.height * meta.scale);
        renderer.uploadOutlines(bytes(outlines));
        renderer.uploadImages(bytes(images));
        renderer.render({ ...meta, instances_le: bytes(instances) }, canvas.width, canvas.height);
        return canvas.toDataURL('image/png');
      };
    }, module);
    const encode = bytes => Buffer.from(bytes).toString('base64');
    return {
      async render({ frame, outlines, images }) {
        const { width, height, scale, bg_r, bg_g, bg_b, instance_count } = frame;
        const png = await page.evaluate(p => window.render(p), {
          meta: { width, height, scale, bg_r, bg_g, bg_b, instance_count },
          instances: encode(frame.instances_le), outlines: encode(outlines), images: encode(images),
        });
        if (!png.startsWith('data:image/png;base64,') || png.length < 1024) throw Error('Empty frame capture');
        return png;
      },
      close: () => browser.close()
    };
  } catch (e) {
    await browser.close();
    throw e;
  }
}
