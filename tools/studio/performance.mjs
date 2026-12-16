import { summary } from './timing.mjs';

// Each round has its own trace clock. Pool observations, never differences
// across rounds. Keep the end frame of each interval for Studio drill-down.
function gaps(frames, round) {
  const ordered = frames.filter(f => f.commit && f.display >= f.commit)
    .sort((a,b) => a.display - b.display);
  return ordered.slice(1).map((f,i) => ({
    value:f.display - ordered[i].display, round, frame:f.id
  }));
}

export function measureInteraction(rounds, isInput = f => f.inputs && f.input) {
  if (!rounds.length) throw Error('Expected at least one round');
  const inputs = [], inputGaps = [], allGaps = [];
  const runs = rounds.map((frames,index) => {
    const round = index + 1;
    const measured = frames.filter(isInput);
    if (!measured.length) throw Error('No measured inputs in round ' + round);
    const span = frames.filter(f => f.id >= measured[0].id && f.id <= measured.at(-1).id);
    const timed = measured.filter(f => f.latency !== null);
    inputs.push(...measured);
    inputGaps.push(...gaps(timed,round));
    allGaps.push(...gaps(span,round));
    const stats = summary(measured);
    return {stats, between:span.filter(f => f.commit).length - stats.submitted,
      frames:measured.map(f => f.id), latencies:measured.map(f => f.latency),
      outcomes:measured.map(f => f.presentResult ?? null)};
  });
  const stats = summary(inputs);
  const p95 = points => points.sort((a,b) => a.value - b.value)[Math.ceil(points.length * .95)-1];
  const inputGap = p95(inputGaps), allGap = p95(allGaps);
  return {stats, gap95:inputGap?.value ?? null, allGap95:allGap?.value ?? null,
    between:runs.reduce((n,r) => n + r.between,0), runs,
    samples:{gap95:inputGap, allGap95:allGap}};
}

// Limits are inclusive. Check coverage independently so dropping late
// presentations cannot make a slow interaction pass by lowering its p95.
export function checkBudget(measurement, limits) {
  const {stats, runs, samples} = measurement;
  const checks = [];
  function check(metric, actual, sample, unit) {
    const limit = limits[metric];
    const minimum = unit === '%';
    if (!Number.isFinite(limit) || limit <= 0 || (minimum && limit > 100))
      throw Error('Invalid budget for ' + metric);
    const pass = Number.isFinite(actual) && (minimum ? actual >= limit : actual <= limit);
    checks.push({metric, actual, limit, unit, pass, round:sample?.round, frame:sample?.frame});
  }
  for (const metric of ['p50','p95']) {
    const value = stats[metric];
    const index = runs.findIndex(run => run.latencies.includes(value));
    const run = runs[index];
    check(metric, value, run && {round:index+1, frame:run.frames[run.latencies.indexOf(value)]}, 'µs');
  }
  for (const metric of ['gap95','allGap95'])
    check(metric, measurement[metric], samples[metric], 'µs');

  const coverage = s => 100 * s.inputSamples / s.attempted;
  const worst = runs.reduce((a,b) => coverage(a.stats) <= coverage(b.stats) ? a : b);
  const missing = {round:runs.indexOf(worst)+1, frame:worst.frames[worst.latencies.indexOf(null)]};
  check('coverage', coverage(stats), missing, '%');
  check('roundCoverage', coverage(worst.stats), missing, '%');
  return checks;
}
