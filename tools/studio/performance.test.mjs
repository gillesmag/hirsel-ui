import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readTrace } from './timing.mjs';
import { measureInteraction, checkBudget } from './performance.mjs';

const frames = (...rows) => readTrace({format:'hirsel.frame-trace.v1', frames:rows});
const frame = (id, display, input = display - 10) =>
  [id,input ? 1 : 0,input ? 64 : 0,input,0,0,0,0,0,0,input ? input+1 : display-1,display,0,0,0];
const limits = {p50:10,p95:15,gap95:20,allGap95:20,coverage:100,roundCoverage:100};

test('pool only within-round presentation intervals, including intervening animations', () => {
  const data = measureInteraction([
    frames(frame(1,10,0),frame(2,100),frame(3,110,0),frame(4,120),frame(5,500,0)),
    frames(frame(6,2000),frame(7,2010),frame(8,2020,2005))
  ]);
  assert.equal(data.between,1);
  assert.equal(data.gap95,20);
  assert.equal(data.allGap95,10);
  assert.equal(data.stats.inputSamples,5);
  assert.ok(checkBudget(data,limits).every(c => c.pass));
  const failures = checkBudget(data,{...limits,p95:14,gap95:19,allGap95:9}).filter(c => !c.pass);
  assert.deepEqual(failures.map(c => [c.metric,c.actual,c.round,c.frame]),[
    ['p95',15,2,8], ['gap95',20,1,4], ['allGap95',10,2,8]
  ]);
});

test('pacing follows presentation order and a pooled nearest rank, not average round p95', () => {
  const data = measureInteraction([
    frames(frame(1,140,100),frame(2,120,110),frame(3,150)),
    frames(...Array.from({length:19},(_,i) => frame(i+1,100+i*10)))
  ]);
  assert.equal(data.gap95,10);
  assert.equal(data.stats.p95,10);
  assert.equal(data.stats.max,40);
  assert.equal(measureInteraction([frames(frame(1,140,100),frame(2,120,110))]).gap95,20);
});

test('a bad round can fail coverage even when pooled latency and coverage pass', () => {
  const data = measureInteraction([
    frames(frame(1,100),frame(2,110),frame(3,120)),
    frames(frame(1,100),frame(2,0,100))
  ]);
  assert.equal(data.stats.p95,10);
  const failures = checkBudget(data,{...limits,coverage:80,roundCoverage:51}).filter(c => !c.pass);
  assert.deepEqual(failures,[{metric:'roundCoverage',actual:50,limit:51,unit:'%',pass:false,round:2,frame:2}]);
  assert.equal(checkBudget(data,limits).find(c => c.metric==='coverage').pass,false);
});

test('empty samples, missing gaps and invalid limits cannot produce a pass', () => {
  assert.throws(() => measureInteraction([]), /round/);
  assert.throws(() => measureInteraction([frames(frame(1,20,0))]), /inputs/);
  const data = measureInteraction([frames(frame(1,0,11))]);
  assert.ok(checkBudget(data,limits).every(c => !c.pass));
  for (const [key,value] of [['p50',undefined],['p95',Infinity],['coverage',101],['gap95',-1]])
    assert.throws(() => checkBudget(data,{...limits,[key]:value}), /Invalid budget/);
});
