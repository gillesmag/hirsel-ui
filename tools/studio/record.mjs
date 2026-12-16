import { mkdir, writeFile } from 'node:fs/promises';
import { join } from 'node:path';
import { createCapture } from './capture.mjs';

export async function record({ title, output, scenes, matrix, make, quick = false, images = true }) {
  const result = { format: 'hirsel.replay.v1', title, scenes: [] };
  await mkdir(output, { recursive: true });
  const capture = images ? await createCapture() : null;
  let failed = false;
  try {
    for (const scene of scenes) {
      const w = await make({ ...scene.options, capture: images });
      const frames = [];
      const start = w.now;
      try {
        await scene.play(w, async (label, action, pass = true) => {
          const selected = w.tree.filter(n => n.flags & 64).at(-1)?.label || '';
          const focus = w.focus?.label || '';
          const value = w.focus?.value || '';
          const frame = {
            label, action, pass, focus, selected, value, time: Math.round((w.now - start) * 1000),
            nodes: w.tree.map(({label, value, role, flags, x, y, w, h, selAnchor, selFocus}) =>
              ({ label, value, role, flags, x, y, w, h, selAnchor, selFocus }))
          };
          if (capture) {
            frame.png = await capture.render(w.snapshot());
            const name = scene.id + '-' + frames.length + '.png';
            await writeFile(join(output, name), Buffer.from(frame.png.split(',')[1], 'base64'));
          }
          if (!pass) failed = true;
          frames.push(frame);
        });
      } finally { w.close(); }
      console.log(scene.title + ' — ' + frames.filter(f => f.pass).length + '/' + frames.length);
      result.scenes.push({ id: scene.id, title: scene.title, frames });
    }
  } finally { await capture?.close(); }
  result.matrix = await matrix(make, quick);
  const { passed, total, stale } = result.matrix;
  result.pass = !failed && passed === total;
  console.log('Input combinations — ' + passed + '/' + total + ', stale values ' + stale);
  if (!result.pass) console.log('First counterexamples', result.matrix.examples);
  await writeFile(join(output, 'run.json'), JSON.stringify(result));
  return result;
}
