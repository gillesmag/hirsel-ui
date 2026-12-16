import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readTrace, summary, perfetto } from './timing.mjs';
import { partition, key, commit, type } from '../../ui_test/replay.mjs';
import { record } from './record.mjs';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const trace = (...frames) => ({ format: 'hirsel.frame-trace.v1', frames });
const row = (id, displayed, input = 5) =>
  [id, input ? 2 : 0, input ? 64 : 0, input, 6, 7, 8, 9, 10, 11, 12, displayed, 8, 21, 33];

test('a late or missing present is never replaced with the CPU submit time', () => {
  const frames = readTrace(trace(row(1,10005), row(2,0), row(3,10007,0)));
  assert.deepEqual(summary(frames), {
    attempted:3, submitted:3, displayed:2, inputSamples:1,
    p50:10000, p95:10000, p99:10000, max:10000
  });
  assert.equal(summary(frames.slice(1)).p95, null);
  const {traceEvents} = perfetto(frames);
  const slices = traceEvents.filter(e => e.ph === 'X');
  assert.equal(slices.length, 23);
  assert.equal(slices.find(s => s.name === 'Frame 1').dur, 10000);
  assert.ok(traceEvents.some(e => e.ph === 'M' && e.args.name === 'UI thread'));
  const present = traceEvents.filter(e => e.name === 'Presentation');
  assert.equal(present.length, 2);
  assert.equal(present[0].dur, 9993);
  assert.equal(present[0].ts, 12);
  assert.equal(present[0].args.frame, 1);
  assert.ok(slices.every(e => e.dur >= 0));
});

test('overlapping Metal presentations get separate lanes in Perfetto', () => {
  const b = row(2, 20000);
  for (let j = 3; j <= 10; j++) b[j] += 100;
  const {traceEvents} = perfetto(readTrace(trace(row(1,10000), b)));
  const ends = new Map();
  for (const e of traceEvents.filter(e => e.ph === 'X')) {
    assert.ok(e.ts >= (ends.get(e.tid) || 0));
    ends.set(e.tid, e.ts + e.dur);
  }
  assert.equal(new Set(traceEvents.filter(e => e.name === 'Presentation').map(e => e.tid)).size,2);
});

test('nearest-rank quantiles sort numerically and keep chronological order', () => {
  const frames = readTrace(trace(...Array.from({length:100}, (_,i) => row(i+1, 1015-i*10))));
  const s = summary(frames);
  assert.deepEqual([s.p50, s.p95, s.p99, s.max], [510, 960, 1000, 1010]);
  assert.equal(frames[0].latency, 1010);
});

test('reject text payloads, duplicate ids, invalid timestamps and oversized captures', () => {
  for (const bad of [null, {}, trace(), trace([1]), trace(row(1,'private')),
    trace(row(1,1.5)), trace(row(1,5_000_001)), trace(row(1,10), row(1,12)),
    trace(...Array.from({length:641}, (_,i) => row(i+1, 15)))]) {
    assert.throws(() => readTrace(bad));
  }
});

test('split a gesture stream at every poll boundary without splitting a key pair', () => {
  const steps = [key(75, 8), type('t'), commit('é'), key(27)];
  const shapes = new Set();
  for (let mask = 0; mask < 8; mask++) {
    const polls = partition(steps, mask);
    assert.deepEqual(polls.flat(), steps.flat());
    assert.ok(polls.every(p => p[0].tag !== 'EvKeyUp'));
    shapes.add(polls.map(p => p.length).join(','));
  }
  assert.equal(shapes.size,8);
});

test('failed assertions still produce an inspectable run and release the machine', async () => {
  const dir = await mkdtemp(join(tmpdir(), 'studio-replay-'));
  let closed = 0;
  try {
    const result = await record({
      title:'Fixture', output:dir, images:false,
      make: async () => ({ now:0, tree:[], close:() => closed++ }),
      scenes:[{id:'one', title:'Single checkpoint', play:(_,snap) => snap('First','Key',false)}],
      matrix:async () => ({total:1, passed:1, stale:0, examples:[]})
    });
    assert.equal(result.pass,false);
    assert.equal(closed,1);
    assert.deepEqual(JSON.parse(await readFile(join(dir,'run.json'),'utf8')), result);
  } finally { await rm(dir, {recursive:true, force:true}); }
});
