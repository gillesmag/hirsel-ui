// The report writer inlines this module and timing.mjs into an offline page.
const paths = {
  replay:'M4 5h16v14H4z M9 5v14 M13 9l4 3-4 3z',
  trace:'M2 12h5l3-9 4 18 3-9h5', upload:'M4 15v5h16v-5M12 16V4m-5 5 5-5 5 5',
  download:'M4 15v5h16v-5M12 4v11m-5-5 5 5 5-5', theme:'M19 16A8 8 0 0 1 8 5a8.6 8.6 0 1 0 11 11z',
  next:'m7 6 8 6-8 6M18 5v14', prev:'m17 6-8 6 8 6M6 5v14', swap:'M4 8h16l-4-4M20 16H4l4 4',
  play:'M7 4v16l12-8z', pause:'M8 5v14m8-14v14', ok:'m5 12 4 4L19 6', fail:'M12 7v6m0 4h.01M22 12a10 10 0 1 1-20 0 10 10 0 0 1 20 0',
  palette:'M9 9h6v6H9z M9 9V6a3 3 0 1 0-3 3h3Zm6 0V6a3 3 0 1 1 3 3h-3Zm0 6v3a3 3 0 1 0 3-3h-3Zm-6 0v3a3 3 0 1 1-3-3h3Z',
  composition:'M4 7V4h16v3m-8-3v16m-4 0h8', scroll:'M5 5h9M5 12h9M5 19h9M19 4v16m-2-2 2 2 2-2m-4-12 2-2 2 2',
  presentation:'M3 4h18v13H3z M9 21h6 M12 17v4 M6 11h3l2-4 3 7 2-3h2',
  controls:'M3 4h18v16H3zM12 4v16', tabs:'M3 7v12h18V7H3Zm0 0V4h7v3m1 4 3 3-3 3m-5-3h8'
};
const $ = id => document.getElementById(id);
function el(tag, name = '', text) {
  const item = document.createElement(tag);
  if (name) item.className = name;
  if (text !== undefined) item.textContent = text;
  return item;
}
function icon(name) {
  const svg = document.createElementNS('http://www.w3.org/2000/svg','svg');
  const path = document.createElementNS(svg.namespaceURI,'path');
  svg.setAttribute('viewBox','0 0 24 24');
  svg.setAttribute('aria-hidden','true');
  Object.entries({d:paths[name] || paths.replay,fill:name==='play'?'currentColor':'none',stroke:'currentColor',
    'stroke-width':name==='pause'?3:1.75,'stroke-linecap':'round','stroke-linejoin':'round'})
    .forEach(([k,v])=>path.setAttribute(k,v));
  svg.append(path);
  return svg;
}
document.querySelectorAll('[data-icon]').forEach(i => i.replaceWith(icon(i.dataset.icon)));
const active = (node,on) => node.setAttribute('aria-pressed',String(on));
const {runs, trace, traceTitle, showTrace} = JSON.parse($('data').textContent);
let pinned;
let index = 0, id, timer, zoom = true, left, right, samples = [], traceFile = '';
const scene = (run, which = id) => run?.scenes.find(s => s.id === which);
const current = () => scene(runs[0]);
const frames = () => current()?.frames || [];
// Never align unrelated steps simply because their counts happen to match.
function aligned(base, other) {
  return other?.frames.length === base.frames.length && base.frames.every((f,i) => f.action === other.frames[i].action);
}
const eligible = () => runs.filter(r => aligned(current(), scene(r)));
const screen = () => !$('replay').hidden;
const valueText = text => text === '' ? 'Empty' : text ?? '—';

function switchView(replay) {
  stop();
  $('replay').hidden = !replay;
  $('trace').hidden = replay;
  active($('replayTab'), replay);
  active($('traceTab'), !replay);
  if (!replay) drawTrace();
}
$('replayTab').onclick = () => switchView(true);
$('traceTab').onclick = () => switchView(false);
$('theme').onclick = () => {
  const html = document.documentElement;
  html.dataset.theme = html.dataset.theme === 'dark' ? 'light' : 'dark';
};
function sidebar() {
  $('empty').hidden = !!runs.length;
  $('content').hidden = !runs.length;
  $('scenes').replaceChildren();
  $('scores').replaceChildren();
  $('count').textContent = runs[0]?.scenes.length || 0;
  if (!runs.length) return;
  for (const s of runs[0].scenes) {
    const button = el('button');
    button.append(icon(s.id),document.createTextNode(s.title),
      el('span','',s.frames.filter(f=>f.pass).length + '/' + s.frames.length));
    active(button, id === s.id);
    button.onclick = () => {
      selectScene(s.id);
      $('scenes').children[runs[0].scenes.indexOf(s)].focus({preventScroll:true});
    };
    $('scenes').append(button);
  }
  $('scores').append(el('h2','','Input checks'));
  for (const run of [left,right].filter((r,i,a) => r?.matrix && a.indexOf(r) === i)) {
    const {total, passed, routed, restored, stale} = run.matrix;
    const score = el('div','score');
    const cls = passed === total ? 'pass' : 'fail';
    score.append(el('small',cls,passed + ' / ' + total),el('b','',run.title));
    const meter = el('div','meter ' + cls);
    const fill = el('div');
    fill.style.width = 100 * passed / total + '%';
    meter.append(fill);
    score.append(meter);
    const detail = el('div','breakdown');
    for (const [label, count] of [['Routed correctly', routed], ['Focus restored', restored], ['Stale values', stale]]) {
      const row = el('div','',label);
      row.append(el('span','',count));
      detail.append(row);
    }
    score.append(detail);
    $('scores').append(score);
  }
  if (!$('scores').querySelector('.score')) $('scores').replaceChildren();
}
function selectScene(which) {
  stop();
  id = which;
  if (!current()) return sidebar();
  if (!eligible().includes(right)) right = runs[0];
  if (!eligible().includes(left) || left === right) left = eligible().find(r => r !== right);
  zoom = ['palette','composition','scroll'].includes(id);
  index = id === 'palette' && frames().length > 1 ? 1 : 0;
  $('title').textContent = current().title;
  $('subtitle').textContent = ({
    palette:'Open the palette and type without waiting for a frame.',
    composition:'Check committed text, focus restoration and undo.',
    scroll:'Follow the list through momentum and a switch to the keyboard.',
    tabs:'Cancel a drag and immediately reorder the same tab.',
    presentation:'Switch presentation modes and check both themes at minimum window size.',
    controls:'Press, move outside, release and split the pane.'
  })[id] || 'Inspect the recorded controls at each checkpoint.';
  $('track').replaceChildren();
  frames().forEach((f,i)=>{
    const b = el('button');
    b.append(el('span','',f.action));
    b.title = f.label;
    b.setAttribute('aria-label', (i+1) + '. ' + f.label + ' · ' + f.action);
    b.onclick = () => go(i);
    $('track').append(b);
  });
  arrange();
}
function arrange() {
  sidebar();
  $('boards').replaceChildren();
  $('source').replaceChildren();
  $('swap').hidden = !left;
  $('zoom').hidden = !['palette','composition','scroll'].includes(id);
  for (const [side, run] of [['left',left],['right',right]]) {
    if (!run) continue;
    const panel = el('article','board');
    panel.id = side;
    const head = el('div','runHeader');
    const select = el('select');
    select.setAttribute('aria-label',side === 'left' ? 'Left run' : 'Right run');
    for (const r of eligible()) {
      select.add(new Option(r.title + (r.reference ? ' · reference':''),runs.indexOf(r),false,r === run));
    }
    select.disabled = select.length < 2;
    select.onchange = () => {
      const next = runs[Number(select.value)];
      if (side === 'left') {
        if (right === next) right = left;
        left = next;
      } else {
        if (left === next) left = right;
        right = next;
      }
      arrange();
      $(side).querySelector('select').focus();
    };
    const status = el('span','status');
    head.append(select,status);
    const preview = el('button','preview');
    preview.setAttribute('aria-label','Toggle detail for ' + run.title);
    preview.onclick = () => setZoom(!zoom);
    preview.disabled = $('zoom').hidden;
    panel.append(head,preview,el('div','readout'));
    $('boards').append(panel);
    if (!run.reference) $('source').add(new Option(run.title,runs.indexOf(run),false,run === right));
  }
  $('inspector').hidden = !$('source').length;
  update();
}
function setZoom(next) { zoom = next; update(); }
$('detail').onclick = () => setZoom(true);
$('window').onclick = () => setZoom(false);
$('swap').onclick = () => { [left,right] = [right,left]; arrange(); };
function metric(label,value) {
  const div = el('div');
  div.append(el('span','',label),el('b','',valueText(value)));
  return div;
}
function drawBoard(side, run) {
  if (!run) return;
  const f = scene(run).frames[index];
  const panel = $(side);
  const badge = panel.querySelector('.status');
  badge.className = 'status';
  if (run.reference) badge.textContent = run.reference.slice(0,7);
  else {
    badge.classList.add(f.pass?'pass':'fail');
    badge.replaceChildren(icon(f.pass?'ok':'fail'),document.createTextNode(f.pass?'Passed':'Failed'));
  }
  const preview = panel.querySelector('.preview');
  active(preview,zoom);
  const image = el('img');
  image.alt = run.title + ' · ' + f.label;
  const query = f.nodes?.find(n => n.role === 4 && n.label.startsWith('Search commands'));
  const expr = f.nodes?.find(n => n.label === 'Hirsel expression');
  // Fit the query and its results to both viewports. Coordinates come from
  // the retained accessibility rectangle, not screenshot pixel matching.
  if (!run.reference && zoom && (query || expr)) {
    const width = f.nodes[0].w || 1190;
    const height = f.nodes[0].h || 780;
    const crop = query ? query.w + 68 : Math.min(width, 540);
    const x = query ? query.x - 34 : Math.max(0, Math.min(width - crop, expr.x - 48));
    const y = query ? query.y - 34 : Math.max(0, Math.min(height - crop*422/540, expr.y - 85));
    image.style.cssText = 'object-fit:fill;inset:auto;';
    image.style.width = width / crop * 100 + '%';
    image.style.height = height / crop * 100 * (540/422) + '%';
    image.style.left = -x / crop * 100 + '%';
    image.style.top = -y / crop * 100 * (540/422) + '%';
    const modal = query && f.nodes.find(n => n.flags & 4096);
    if (modal) {
      // The detail view isolates the modal. Window always shows the original image.
      const bounds = [modal.y / height, 1 - (modal.x + modal.w) / width,
        1 - (modal.y + modal.h) / height, modal.x / width].map(v => 100*v + '%').join(' ');
      image.style.clipPath = 'inset(' + bounds + ' round 1.65% 1.65% 1% 1% / 2.56% 2.56% 1.54% 1.54%)';
    }
  }
  preview.style.aspectRatio = zoom ? '540 / 422' : '1190 / 780';
  if (f.png) {
    image.src = f.png;
    preview.replaceChildren(image);
  } else preview.replaceChildren(el('small','','Run record to include screenshots'));
  const readout = panel.querySelector('.readout');
  if (run.reference) {
    const note = metric('Headless reference · ' + run.title,'Settled palette · 540 × 422');
    note.classList.add('ref');
    readout.replaceChildren(note);
  } else if (['palette','composition'].includes(id)) {
    readout.replaceChildren(metric('Palette query',query?.value ?? 'Closed'),metric('Editor text',expr?.value));
  } else if (id === 'tabs') {
    readout.replaceChildren(...f.nodes.filter(n=>n.role===24).slice(0,2).map((t,i)=>metric('Tab ' + (i+1),t.label)));
  } else if (id === 'controls') {
    readout.replaceChildren(metric('Pane count',f.nodes.filter(n=>n.label==='Split right').length),metric('Focus',f.focus || '—'));
  } else {
    readout.replaceChildren(metric('Selection',f.selected || '—'),metric('Keyboard focus',query?'Palette':f.focus || '—'));
  }
}
function inspect() {
  const f = scene(runs[Number($('source').value)])?.frames[index];
  const nodes = f?.nodes || [];
  $('nodeCount').textContent = nodes.length + ' nodes';
  if (!$('inspector').open) return;
  const table = el('table');
  const head = table.createTHead().insertRow();
  for (const col of ['Label','Value','State','Position','Size']) head.append(el('th','',col));
  const body = table.createTBody();
  for (const n of nodes) {
    if (!(n.label + ' ' + n.value).toLowerCase().includes($('filter').value.toLowerCase())) continue;
    const row = body.insertRow();
    const flags = [[1,'Focused'],[2,'Disabled'],[64,'Selected'],[512,'Toggle'],[1024,'Pressed'],[2048,'Popup'],[4096,'Modal']]
      .filter(([flag]) => n.flags & flag).map(([,label]) => label);
    if (n.role === 4) flags.push(n.selAnchor + ' → ' + n.selFocus);
    for (const v of [n.label || '—', n.value, flags.join(' · '), Math.round(n.x) + ', ' + Math.round(n.y),
       Math.round(n.w) + ' × ' + Math.round(n.h)]) row.insertCell().textContent = v;
  }
  $('nodes').replaceChildren(body.rows.length ? table : el('p','','No matching controls.'));
}
$('inspector').ontoggle = $('filter').oninput = $('source').onchange = inspect;
function update() {
  if (!current()) return;
  active($('detail'), zoom);
  active($('window'), !zoom);
  drawBoard('left',left);
  drawBoard('right',right);
  $('stage').textContent = frames()[index].label;
  $('position').textContent = (index + 1) + ' / ' + frames().length;
  $('play').disabled = frames().length < 2;
  $('previous').disabled = index === 0;
  $('next').disabled = index === frames().length - 1;
  Array.from($('track').children).forEach((b,i) => {
    active(b,i === index);
    b.classList.toggle('past',i<=index);
    const issue = [left,right].some(r=>scene(r)?.frames[i].pass === false);
    b.querySelector('i')?.remove();
    if (issue) b.append(el('i','flag'));
    b.title = frames()[i].label + (issue?' · Failed in a run':'');
  });
  inspect();
}
function stop() {
  clearTimeout(timer);
  timer = null;
  $('play').replaceChildren(icon('play'));
  $('play').setAttribute('aria-label','Play');
}
function go(next) {
  stop();
  index = Math.max(0,Math.min(frames().length - 1,next));
  update();
}
function play() {
  if (timer) return stop();
  if (frames().length < 2) return;
  if (index >= frames().length - 1) go(0);
  $('play').replaceChildren(icon('pause'));
  $('play').setAttribute('aria-label','Pause');
  const schedule = () => {
    timer = setTimeout(() => {
      index++;
      update();
      if (index === frames().length - 1) stop();
      else schedule();
    }, 550 / Number($('speed').value));
  };
  schedule();
}
$('play').onclick = play;
$('next').onclick = () => go(index+1);
$('previous').onclick = () => go(index-1);
document.addEventListener('keydown', e => {
  if (e.altKey || e.ctrlKey || e.metaKey || e.target.closest('input,select,summary') || !screen() || !current()) return;
  if (e.key === 'ArrowRight') go(index+1);
  else if (e.key === 'ArrowLeft') go(index-1);
  else if (e.key === ' ' && !e.target.closest('button')) play();
  else return;
  e.preventDefault();
});

const ms = us => us === null ? '—' : (us / 1000).toFixed(2) + ' ms';
function showDiagnostics(f) {
  const metal = $('metal'), detail = $('dispatchDetail');
  metal.replaceChildren();
  detail.replaceChildren();
  metal.hidden = f.trigger === undefined;
  detail.hidden = !f.longestKind;
  if (metal.hidden) return;
  const metric = (parent, name, value) => {
    const item = el('span','',name+' ');
    item.append(el('b','',value));
    parent.append(item);
  };
  if (f.trigger) metal.append(el('b','hitch', f.trigger === 1 ? 'CPU hitch' : 'Display hitch'));
  if (f.mode) metric(metal,'Presentation',presentationNames[f.mode]);
  if (f.presentResult !== undefined && f.presentResult !== 2) metric(metal,'Metal',resultNames[f.presentResult]);
  if (f.commit && f.transactionReady >= f.commit) metric(metal,'Wait until scheduled',ms(f.transactionReady-f.commit));
  if (f.commit && f.presentCallback >= f.commit) metric(metal,'Callback after submit',ms(f.presentCallback-f.commit));
  if (f.refresh) metric(metal,'Display link',ms(f.refresh));
  else if (f.nominal) metric(metal,'Nominal minimum',ms(f.nominal));
  if (f.inFlight) metric(metal,'Commands in flight',f.inFlight);
  if (f.olderDisplays !== undefined) metric(metal,'Older frames awaiting display',f.olderDisplays);
  if (f.commit && f.scheduled >= f.commit) metric(metal,'Scheduled callback',ms(f.scheduled-f.commit));
  if (f.kernelStart && f.kernelEnd >= f.kernelStart) metric(metal,'Driver',ms(f.kernelEnd-f.kernelStart));
  if (f.longestKind) {
    detail.append(el('strong','','Longest dispatch step · '+detailNames[f.longestKind-1]+' · '+ms(f.longestDuration)));
    detailKeys.forEach((key,i) => metric(detail,detailNames[i],ms(f[key])));
  }
}
function pickFrame(i) {
  const sample = samples[i];
  $('scrub').value = i;
  Array.from($('bars').children).forEach((b,j)=>active(b, i===j));
  $('frameLabel').textContent = 'Frame ' + sample.id + ' · ' + (sample.latency !== null ? ms(sample.latency) : sample.display?'No timed input':'Display unconfirmed');
  $('counter').textContent = sample.inputs + (sample.inputs === 1 ? ' input · ' : ' inputs · ') + sample.laidOut + ' laid out · ' + sample.painted + ' painted · ' + sample.reused + ' reused';
  const base = Math.min(...[sample.input, sample.poll, ...sample.intervals.map(t=>t?.start)].filter(Boolean), 5_000_000);
  const span = Math.max(1,...sample.intervals.map(t=>t ? t.start+t.duration-base:0));
  $('phases').replaceChildren();
  showDiagnostics(sample);
  sample.labels.forEach((name, j) => {
    const row = el('div','phase'), band=el('div'), t=sample.intervals[j];
    if (name === 'GPU execution') row.classList.add('gpu');
    if (name === 'Presentation' || name === 'Display wait') row.classList.add('present');
    if (t && t.duration > 0) {
      const strip = el('i');
      strip.style.marginLeft = (t.start-base)*100/span + '%';
      strip.style.width = t.duration*100/span + '%';
      band.append(strip);
    }
    row.append(el('span','',name),band,el('b','',t ? ms(t.duration):'—'));
    $('phases').append(row);
  });
  $('durations').textContent = sample.gpuTimed ?
    'GPU queue runs from commit to execution. Display wait ends at the reported presentation. Driver and callback timings can overlap these phases.' :
    'Queue time starts with the earliest timestamped input in this poll. Presentation covers commit to display when GPU timing is unavailable.';
}
$('pin').onclick = () => {
  pinned = pinned ? undefined : { stats:summary(samples), name:traceFile, samples };
  drawTrace();
};
function drawTrace() {
  $('traceEmpty').hidden = !!samples.length;
  $('traceView').hidden = !samples.length;
  if (!samples.length) return;
  const s = summary(samples);
  $('traceName').textContent = traceFile + ' · ' + s.submitted + ' submitted · ' + s.displayed + ' displayed';
  $('pin').textContent = pinned ? 'Unpin baseline' : 'Pin baseline';
  $('baseline').hidden = !pinned;
  if (pinned) {
    $('baseline').textContent = 'Baseline · ' + pinned.name + (pinned.samples === samples ?
      ' · Import or paste another trace to compare.' : ' · Deltas show current minus baseline. Use the same workload and display.');
  }
  $('stats').replaceChildren();
  for (const [label, key] of [['Timed samples','inputSamples'],['Median','p50'],['p95','p95'],['p99','p99'],['Slowest','max']]) {
    const entry = el('div');
    const format = key === 'inputSamples' ? String : ms;
    entry.append(el('small','',label),el('b','',format(s[key])));
    if (pinned && pinned.samples !== samples) {
      const before = pinned.stats[key];
      const delta = s[key] === null || before === null ? null : s[key]-before;
      const change = delta === null ? '—' : (delta>0?'+':'')+format(delta);
      entry.append(el('small','',change+'  ·  was '+format(before)));
    }
    $('stats').append(entry);
  }
  $('bars').replaceChildren();
  $('bars').classList.toggle('dense',samples.length>240);
  samples.forEach((f,i)=>{
    const b = el('button', f.latency === null ? 'pending':'');
    if (f.trigger) b.classList.add('hitch');
    b.style.height = f.latency === null ? '4px' : 100*f.latency/Math.max(1,s.max) + '%';
    b.title = 'Frame ' + f.id + ' · ' + ms(f.latency) + (f.trigger ? ' · Hitch' : '');
    b.setAttribute('aria-label',b.title);
    b.tabIndex = -1;
    b.onclick = () => pickFrame(i);
    $('bars').append(b);
  });
  const trigger = samples.findIndex(f => f.trigger);
  $('trigger').hidden = trigger < 0;
  $('trigger').onclick = () => pickFrame(trigger);
  $('timingNote').textContent = 'Gray marks frames without a complete timing sample.' +
    (trigger < 0 ? '' : ' The marked hitch is frame ' + samples[trigger].id + '.');
  $('scrub').max = samples.length-1;
  $('scrub').oninput = () => pickFrame(Number($('scrub').value));
  $('worst').disabled = s.max === null;
  $('worst').onclick = () => pickFrame(samples.findIndex(f=>f.latency === s.max));
  if (trigger >= 0) pickFrame(trigger);
  else if (s.max === null) pickFrame(0);
  else $('worst').onclick();
}
$('export').onclick = () => {
  const file = new Blob([JSON.stringify(perfetto(samples))], {type:'application/json'});
  const a = el('a');
  a.href = URL.createObjectURL(file);
  a.download = 'hirsel-perfetto.json';
  a.click();
  setTimeout(()=>URL.revokeObjectURL(a.href),1000);
};
function validate(run) {
  if (run?.format !== 'hirsel.replay.v1' || !Array.isArray(run.scenes) || !run.scenes.length ||
      typeof run.title !== 'string' || run.scenes.length > 100) throw Error('Expected a recorded replay or frame trace.');
  for (const s of run.scenes) {
    if (!Array.isArray(s.frames) || !s.frames.length || s.frames.length > 1000 ||
        typeof s.title !== 'string' || typeof s.id !== 'string') throw Error('Invalid scene.');
    for (const f of s.frames) {
      if (f.png && (typeof f.png !== 'string' || !/^data:image\/png;base64,[a-z0-9+/=]+$/i.test(f.png))) throw Error('Expected a PNG snapshot.');
      if (typeof f.action !== 'string' || typeof f.label !== 'string' ||
          (!run.reference && (!Array.isArray(f.nodes) || f.nodes.some(n => typeof n?.label !== 'string'))))
        throw Error('Invalid checkpoint.');
    }
  }
  return run;
}
function showError(message) {
  $('alert').hidden = !message;
  $('alert').textContent = message;
}
document.addEventListener('paste', e => {
  if (e.target.closest?.('input,textarea,[contenteditable]')) return;
  const text = e.clipboardData?.getData('text/plain') || '';
  if (text.length > 262144 || !text.includes('hirsel.frame-trace.v')) return;
  e.preventDefault();
  try {
    samples = readTrace(JSON.parse(text));
    traceFile = 'Pasted capture';
    showError('');
    switchView(false);
  } catch { showError('Could not read the pasted frame trace.'); }
});
for (const b of [$('load'), ...document.querySelectorAll('.import')]) b.onclick = () => $('file').click();
$('file').onchange = async () => {
  showError('');
  try {
    for (const file of $('file').files) {
      if (file.size > 64*1024*1024) throw Error('Choose a file smaller than 64 MB.');
      const item = JSON.parse(await file.text());
      if (isTrace(item?.format)) {
        samples = readTrace(item);
        traceFile = file.name;
        switchView(false);
      } else {
        validate(item);
        const matched = (runs[0] || item).scenes.filter(base => aligned(base, scene(item, base.id)));
        if (!matched.length) throw Error('This run has no matching checkpoint sequence.');
        if (!runs.length) runs.push(item);
        else runs.splice(1,0,item);
        left = runs[1]; right = runs[0];
        selectScene(matched.find(s => s.id === id)?.id ?? matched[0].id);
        switchView(true);
      }
    }
  } catch(e) { showError('Could not import file. ' + e.message); }
  $('file').value = '';
};
try {
  if (trace) {
    samples = readTrace(trace);
    traceFile = traceTitle || 'Included capture';
  }
  for (const run of runs) validate(run);
  selectScene(runs[0]?.scenes[0]?.id);
  switchView(!samples.length || (!!runs.length && !showTrace));
  if (trace) {
    // Following two links into the same report only changes its fragment.
    // A subsequently imported capture has an unrelated set of frame IDs.
    const included = samples;
    const followFrame = () => {
      if (samples !== included) return;
      const requested = Number(new URLSearchParams(location.hash.slice(1)).get('frame'));
      const selected = samples.findIndex(f => f.id === requested);
      if (selected < 0) return;
      if (screen()) switchView(false);
      pickFrame(selected);
    };
    followFrame();
    window.addEventListener('hashchange',followFrame);
  }
} catch(e) { showError(e.message); }
