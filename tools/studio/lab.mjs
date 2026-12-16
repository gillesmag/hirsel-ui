#!/usr/bin/env node
import { parseArgs } from 'node:util';
import { readFile, mkdir, writeFile } from 'node:fs/promises';
import { resolve, dirname, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { readTrace, summary, perfetto } from './timing.mjs';
import { record } from './record.mjs';

const str = { type: 'string' };
const { positionals, values: opt } = parseArgs({ allowPositionals: true, options: {
  sdk:str, scenarios:str, output:str, title:str, run:str, baseline:str, trace:str, 'trace-title':str, references:str,
  quick:{ type:'boolean' }, 'show-trace':{ type:'boolean' }, help:{ type:'boolean' },
} });
const [cmd] = positionals;
const json = async file => JSON.parse(await readFile(file, 'utf8'));
const source = name => readFile(new URL(name, import.meta.url), 'utf8');
if (opt.help || !cmd) {
  console.log('lab.mjs check|record --sdk DIR --scenarios FILE --output DIR [--title NAME] [--quick]');
  console.log('lab.mjs report --output FILE.html [--run FILE] [--baseline FILE] [--trace FILE] [--show-trace] [--references DIR]');
  console.log('lab.mjs trace --trace FILE [--output PERFETTO.json]');
} else if (cmd === 'check' || cmd === 'record') {
  const suite = await import(pathToFileURL(resolve(opt.scenarios)));
  const run = await record({ make: await suite.workbench(opt.sdk), scenes:suite.scenes, matrix:suite.matrix,
    title:opt.title || 'Current', output:opt.output, quick:opt.quick, images:cmd === 'record' });
  if (!run.pass) process.exitCode = 1;
} else if (cmd === 'trace') {
  const rows = readTrace(await json(opt.trace));
  console.log(JSON.stringify({ unit:'µs', ...summary(rows) }, null, 2));
  if (opt.output) await writeFile(opt.output, JSON.stringify(perfetto(rows)));
} else if (cmd === 'report') {
  const data = { runs:[], trace:null };
  if (opt.trace) {
    data.trace = await json(opt.trace);
    readTrace(data.trace);
    data.traceTitle = opt['trace-title'];
    data.showTrace = opt['show-trace'] ?? false;
  }
  for (const file of [opt.run, opt.baseline].filter(Boolean)) data.runs.push(await json(file));
  if (opt.references) {
    const scene = data.runs[0]?.scenes.find(s => s.id === 'palette');
    if (!scene || scene.frames.length !== 6) throw Error('The reference scene requires six palette checkpoints');
    for (const name of ['Rune','GPUI']) {
      const id = name.toLowerCase(), dir = opt.references;
      const revision = (await readFile(join(dir, id + '.revision'), 'utf8')).trim();
      const frames = [];
      for (const [i, f] of scene.frames.entries()) {
        const png = await readFile(join(dir, id + '-' + i + '.png'));
        frames.push({label:f.label, action:f.action, time:f.time, png:'data:image/png;base64,' + png.toString('base64')});
      }
      data.runs.push({format:'hirsel.replay.v1', title:name, reference:revision,
        scenes:[{ id:'palette', title:scene.title, frames }]});
    }
  }
  const styles = await source('lab.css');
  const js = (await source('timing.mjs')).replace(/^export /gm, '') + '\n' + await source('viewer.js');
  const template = await source('lab.html');
  const html = template.replace('/*STYLES*/', () => styles)
    .replace('/*SCRIPT*/', () => js)
    .replace('/*DATA*/', () => JSON.stringify(data).replaceAll('<', '\\u003c'));
  await mkdir(dirname(resolve(opt.output)), { recursive:true });
  await writeFile(opt.output, html);
  console.log(resolve(opt.output));
} else throw Error('Unknown command ' + cmd);
