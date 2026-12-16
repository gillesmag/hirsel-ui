// The same decoder feeds Studio, CI summaries and Perfetto. Each row describes
// one attempted frame. Only positive Metal timestamps count as presentations.
export const phases = ['Event queue', 'Dispatch', 'Update', 'Layout', 'Paint', 'Upload + acquire', 'Encode', 'Presentation'];
export const fields = ['id','inputs','mask','input','poll','dispatch','update','layout','paint','acquire','commit','display','laidOut','painted','reused'];

export function readTrace(trace) {
  if (trace?.format !== 'hirsel.frame-trace.v1' || !Array.isArray(trace.frames) ||
      !trace.frames.length || trace.frames.length > 640) throw Error('Expected a Hirsel frame trace');
  let last = 0;
  return trace.frames.map(row => {
    if (!Array.isArray(row) || row.length !== fields.length ||
        row.some(n => !Number.isSafeInteger(n) || n < 0) || row[0] <= last ||
        row[1] > 128 || row[2] > 0x7fff || row.slice(3,12).some(t => t > 5_000_000))
      throw Error('Invalid frame sample');
    last = row[0];
    const stamps = row.slice(3, 12);
    const intervals = phases.map((name,i) => {
      const start = stamps[i], end = stamps[i + 1];
      return start && end >= start ? {name, start, duration: end - start} : null;
    });
    const data = Object.fromEntries(fields.map((f,i) => [f, row[i]]));
    const latency = data.inputs && data.input && data.commit && data.display >= data.commit && data.commit >= data.input
      ? data.display - data.input : null;
    return { ...data, intervals, latency };
  });
}

export function summary(frames) {
  const values = frames.map(r => r.latency).filter(n => n !== null).sort((a,b) => a - b);
  const p = n => values[Math.ceil(values.length * n / 100) - 1] ?? null;
  return { attempted: frames.length, submitted: frames.filter(r => r.commit).length,
    displayed: frames.filter(r => r.display).length, inputSamples: values.length,
    p50: p(50), p95: p(95), p99: p(99), max: p(100) };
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
    traceEvents.push({name, cat:'hirsel', pid:1, tid:lane.tid,
      ph:'X', ts:start, dur:duration, args:{frame:frame.id, inputs:frame.inputs,
        input_mask:frame.mask, layout:frame.laidOut, paint:frame.painted, reused:frame.reused}});
  }
  for (const f of frames) {
    if (f.latency !== null) {
      interval('Input to display', 'Frame ' + f.id, f.input, f.latency, f);
    }
    for (const [index, phase] of f.intervals.entries()) {
      if (!phase) continue;
      const group = index === 0 || index === phases.length - 1 ? phase.name : 'UI thread';
      interval(group, phase.name, phase.start, phase.duration, f);
    }
  }
  return {displayTimeUnit:'ms', traceEvents};
}
