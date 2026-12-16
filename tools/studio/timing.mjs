// The same decoder feeds Studio, CI summaries and Perfetto. Each row describes
// one attempted frame. Only positive Metal timestamps count as presentations.
export const phases = ['Event queue', 'Dispatch', 'Update', 'Layout', 'Paint', 'Upload + acquire', 'Encode', 'Presentation'];
export const fields = ['id','inputs','mask','input','poll','dispatch','update','layout','paint','acquire','commit','display','laidOut','painted','reused'];
const metalFields = [...fields, 'scheduled','gpuStart','gpuEnd','kernelStart','kernelEnd',
  'inFlight','acquireStart','refresh','nominal','routing','actions','reconcile','host',
  'longestStart','longestDuration','longestKind','trigger'];
const detailNames = ['Event routing','Actions and focus','Rebuild layout','Host signals'];
const detailKeys = ['routing','actions','reconcile','host'];
const postPhases = ['GPU queue','GPU execution','Display wait'];
const formats = new Map([
  ['hirsel.frame-trace.v1', fields],
  ['hirsel.frame-trace.v2', metalFields],
  ['hirsel.frame-trace.v3', [...metalFields,'mode']],
  ['hirsel.frame-trace.v4', [...metalFields,'mode','transactionReady','presentCallback','presentResult']]
]);
export const presentationNames = ['Unavailable','Standard','Low latency','Live resize'];
export const resultNames = ['No submission','Awaiting callback','Timestamp reported','No presentation time'];
export const isTrace = format => formats.has(format);

export function readTrace(trace) {
  if (!isTrace(trace?.format) || !Array.isArray(trace.frames) ||
      !trace.frames.length || trace.frames.length > 640) throw Error('Expected a Hirsel frame trace');
  const names = formats.get(trace.format);
  const metal = names !== fields;
  let last = 0;
  let presentations = [];
  return trace.frames.map((row, i) => {
    if (!Array.isArray(row) || row.length !== names.length ||
        row.some(n => !Number.isSafeInteger(n) || n < 0) || row[0] <= last ||
        row[1] > 128 || row[2] > 0x7fff || row.slice(3,12).some(t => t > 5_000_000) ||
        (metal && (row.slice(15,20).some(t => t > 5_000_000) || row[21] > 5_000_000 ||
          row[28] > 5_000_000 || row[30] > 4 || row[31] > 2 || row[32] > 3 ||
          (row.length === 36 && (row[33] > 5_000_000 || row[34] > 5_000_000 ||
            row[35] > 3 || (row[11] && row[35] !== 2))) || (row[31] && i !== trace.frames.length-1))))
      throw Error('Invalid frame sample');
    last = row[0];
    const f = Object.fromEntries(names.map((name,j) => [name, row[j]]));
    const stamps = row.slice(3, 12);
    const labels = phases.slice();
    if (f.acquireStart) {
      stamps.splice(6,0,f.acquireStart);
      labels.splice(5,1,'Upload + sync','Get drawable');
    }
    // Never invent a GPU interval, or count an unconfirmed display as complete.
    const gpuTimed = !!(f.commit && f.gpuStart >= f.commit && f.gpuEnd >= f.gpuStart &&
      (!f.display || f.display >= f.gpuEnd));
    if (gpuTimed) {
      stamps.splice(-1,0,f.gpuStart,f.gpuEnd);
      labels.splice(-1,1,...postPhases);
    }
    const intervals = labels.map((name,j) => {
      const start = stamps[j], end = stamps[j + 1];
      return start && end >= start ? {name, start, duration: end - start} : null;
    });
    const latency = f.inputs && f.input && f.commit && f.display >= f.commit && f.commit >= f.input
      ? f.display - f.input : null;
    // Only count older frames with a confirmed future presentation. Missing
    // callbacks cannot distinguish a pending drawable from a discarded one.
    if (metal && f.commit) {
      presentations = presentations.filter(t => t > f.commit);
      f.olderDisplays = presentations.length;
      if (f.display > f.commit) presentations.push(f.display);
    }
    return { ...f, labels, intervals, latency, gpuTimed };
  });
}

function quantile(values, p) {
  return values[Math.ceil(values.length * p / 100) - 1] ?? null;
}

export function summary(frames) {
  const values = frames.map(r => r.latency).filter(n => n !== null).sort((a,b) => a - b);
  const stats = { attempted: frames.length, submitted: frames.filter(r => r.commit).length,
    displayed: frames.filter(r => r.display).length, inputSamples: values.length,
    p50: quantile(values,50), p95: quantile(values,95), p99: quantile(values,99), max: quantile(values,100) };
  if (frames[0]?.trigger !== undefined) {
    const timed = frames.filter(f => f.latency !== null);
    const gpu = timed.filter(f => f.gpuTimed);
    const dist = numbers => {
      numbers.sort((a,b)=>a-b);
      return { samples:numbers.length, p50:quantile(numbers,50), p95:quantile(numbers,95) };
    };
    stats.metal = {
      inputToCommit: dist(timed.map(f => f.commit-f.input)),
      commitToDisplay: dist(timed.map(f => f.display-f.commit)),
      gpuQueue: dist(gpu.map(f => f.gpuStart-f.commit)),
      gpuExecution: dist(gpu.map(f => f.gpuEnd-f.gpuStart)),
      displayWait: dist(gpu.map(f => f.display-f.gpuEnd)),
      refreshInterval: dist(timed.map(f => f.refresh).filter(Boolean)),
      peakCommands: Math.max(0,...timed.map(f => f.inFlight)),
      peakOlderDisplays: Math.max(0,...timed.map(f => f.olderDisplays)),
    };
    if (frames[0].mode !== undefined) {
      stats.presentation = {};
      for (const f of timed) {
        const label = presentationNames[f.mode];
        stats.presentation[label] = (stats.presentation[label] || 0) + 1;
      }
    }
    if (frames[0].presentResult !== undefined) {
      stats.results = Object.fromEntries(resultNames.map((name,i) =>
        [name,frames.filter(f => f.presentResult === i).length]));
      stats.metal.transactionWait = dist(frames.filter(f => f.commit && f.transactionReady >= f.commit)
        .map(f => f.transactionReady-f.commit));
    }
    const f = frames.find(r => r.trigger);
    if (f) stats.hitch = { frame:f.id, crossedBy:f.trigger === 1 ? 'CPU' : 'display',
      longestDispatchStep:detailNames[f.longestKind-1] ?? null, duration:f.longestDuration };
  }
  return stats;
}

export function perfetto(frames) {
  // Perfetto requires non-overlapping complete events on a single thread.
  // A new frame can be in flight while an earlier drawable awaits display.
  const traceEvents = [{ name:'process_name', ph:'M', pid:1, tid:0, ts:0,
    args:{name:'Hirsel · Frame trace'} }];
  const tracks = new Map();
  let nextTid = 1;
  function interval(group, name, start, duration, frame) {
    if (!tracks.has(group)) tracks.set(group, []);
    const lanes = tracks.get(group);
    let lane = lanes.find(l => l.free <= start);
    if (!lane) {
      lane = { tid:nextTid++ };
      lanes.push(lane);
      const label = group + (lanes.length > 1 ? ' ' + lanes.length : '');
      traceEvents.push({name:'thread_name', ph:'M', pid:1, tid:lane.tid, ts:0, args:{name:label}});
    }
    lane.free = start + duration;
    const args = {frame:frame.id, inputs:frame.inputs, input_mask:frame.mask, layout:frame.laidOut,
      paint:frame.painted, reused:frame.reused};
    if (frame.trigger !== undefined) {
      Object.assign(args, {commands_in_flight:frame.inFlight, older_displays:frame.olderDisplays,
        refresh_us:frame.refresh, nominal_us:frame.nominal, trigger:frame.trigger});
      if (frame.mode) args.presentation = presentationNames[frame.mode];
      if (frame.presentResult !== undefined) args.present_result = resultNames[frame.presentResult];
      if (name === 'Dispatch') detailKeys.forEach(key => args[key+'_us'] = frame[key]);
    }
    traceEvents.push({name, cat:'hirsel', pid:1, tid:lane.tid,
      ph:'X', ts:start, dur:duration, args});
  }
  for (const f of frames) {
    if (f.latency !== null) interval('Input to display', 'Frame ' + f.id, f.input, f.latency, f);
    for (const phase of f.intervals) {
      if (!phase) continue;
      const group = phase.name === 'Event queue' || phase.name === 'Presentation' ||
        postPhases.includes(phase.name) ? phase.name : 'UI thread';
      interval(group, phase.name, phase.start, phase.duration, f);
    }
    if (f.commit && f.transactionReady >= f.commit)
      interval('Resize transaction','Wait until scheduled',f.commit,f.transactionReady-f.commit,f);
    if (f.presentCallback)
      interval('Metal callback',f.presentResult === 3 ? 'No presentation time' : 'Presentation callback',
        f.presentCallback,0,f);
    if (f.scheduled && f.scheduled >= f.commit)
      interval('Metal scheduling', 'Scheduled callback', f.scheduled, 0, f);
    if (f.kernelStart && f.kernelEnd >= f.kernelStart)
      interval('Metal driver', 'Kernel scheduling', f.kernelStart, f.kernelEnd-f.kernelStart, f);
    if (f.longestKind && f.longestStart && f.longestDuration && f.longestStart + f.longestDuration <= f.dispatch)
      interval('Longest dispatch step', detailNames[f.longestKind-1], f.longestStart, f.longestDuration, f);
    if (f.trigger) {
      const start = f.input || f.poll;
      const end = f.trigger === 2 ? f.display : f.commit || f.acquire || f.acquireStart;
      if (start && end >= start)
        interval('Hitches', f.trigger === 1 ? 'CPU hitch' : 'Display hitch', start, end-start, f);
    }
  }
  return {displayTimeUnit:'ms', traceEvents};
}
