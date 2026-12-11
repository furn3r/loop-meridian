import { createHash } from 'node:crypto';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const bank = path.join(root, 'Bank');
const manifest = [];
const rate = 32000;
const tau = 2 * Math.PI;
const cc0 = 'https://creativecommons.org/publicdomain/zero/1.0/';
const original = 'V Takt Synthesis';
const pitches = ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B'];
const midiHz = midi => 440 * 2 ** ((midi - 69) / 12);
const clamp = (x, a, b) => Math.min(b, Math.max(a, x));
const hash = data => createHash('sha256').update(data).digest('hex');
const noteNumber = name => (pitches.indexOf(name.slice(0, -1)) + 12 * (Number(name.at(-1)) + 1));

function random(seed) {
  let state = seed | 0;
  return () => {
    state ^= state << 13;
    state ^= state >>> 17;
    state ^= state << 5;
    return (state >>> 0) / 2147483648 - 1;
  };
}
function audio(seconds) {
  return [new Float32Array(Math.round(seconds * rate)), new Float32Array(Math.round(seconds * rate))];
}
function encode(channels, peak = 0.81) {
  let maximum = 0.0001;
  for (const channel of channels) for (const value of channel) maximum = Math.max(maximum, Math.abs(value));
  const count = channels[0].length;
  const wav = Buffer.alloc(44 + count * 4);
  wav.write('RIFF');
  wav.writeUInt32LE(wav.length - 8, 4);
  wav.write('WAVEfmt ', 8);
  wav.writeUInt32LE(16, 16);
  wav.writeUInt16LE(1, 20);
  wav.writeUInt16LE(2, 22);
  wav.writeUInt32LE(rate, 24);
  wav.writeUInt32LE(rate * 4, 28);
  wav.writeUInt16LE(4, 32);
  wav.writeUInt16LE(16, 34);
  wav.write('data', 36);
  wav.writeUInt32LE(count * 4, 40);
  for (let i = 0; i < count; i++) {
    for (let c = 0; c < 2; c++) wav.writeInt16LE(Math.round(32767 * peak * channels[c][i] / maximum), 44 + 4 * i + 2 * c);
  }
  return wav;
}
function add(channels, start, duration, pan, render, gain = 1, wrap = false) {
  const base = Math.round(start * rate);
  const count = Math.round(duration * rate);
  const gains = [Math.sqrt(1 - pan), Math.sqrt(pan)].map(value => value * gain);
  for (let i = 0; i < count; i++) {
    const position = wrap ? (base + i) % channels[0].length : base + i;
    if (position >= channels[0].length) break;
    const fade = Math.min(1, i / 45, (count - 1 - i) / Math.min(350, count / 4));
    const value = render(i / rate, i) * fade;
    channels[0][position] += value * gains[0];
    channels[1][position] += value * gains[1];
  }
}
function drum(role, variation, seed) {
  const noise = random(seed);
  const v = (variation + 1) / 9;
  let low = 0;
  return t => {
    const white = noise();
    low += (white - low) * (0.12 + 0.20 * v);
    const high = white - low;
    if (role === 'Kick') {
      const decay = 0.045 + 0.17 * v;
      const fundamental = 43 + 22 * v;
      const sweep = 105 + 155 * (1 - v);
      const phase = tau * (fundamental * t + sweep * 0.022 * (1 - Math.exp(-t / 0.022)));
      return Math.tanh(1.7 * Math.sin(phase)) * Math.exp(-t / decay) + 0.22 * high * Math.exp(-t * 116);
    }
    if (role === 'Snare') {
      const body = Math.sin(tau * ((152 + v * 90) * t + 0.48 * (1 - Math.exp(-t * 95))));
      return body * 0.42 * Math.exp(-t * (26 - v * 7)) + high * Math.exp(-t * (12 + 10 * v));
    }
    if (role === 'Clap') {
      const bounce = [0, 0.009 + v * 0.004, 0.021 + v * 0.004, 0.033 + v * 0.006]
        .reduce((sum, at) => sum + (t >= at ? Math.exp(-(t - at) * 124) : 0), 0);
      return (0.72 * high + 0.52 * low) * (bounce + 0.40 * Math.exp(-t * (14 + v * 9)));
    }
    if (role === 'Hat') {
      const metal = [4019, 5333, 6263, 7727, 9391].reduce((sum, f, i) => sum + Math.sin(tau * f * t * (0.98 + v * .06) + i) * .10, 0);
      return (0.66 * high + metal) * Math.exp(-t / (0.022 + 0.115 * v ** 2));
    }
    const resonator = Math.sin(tau * ((220 + 590 * v) * t + (1 - Math.exp(-t * 90)) / 1.8)) +
      0.35 * Math.sin(tau * (611 + 710 * v) * t);
    return 0.68 * resonator * Math.exp(-t * (8 + 22 * v)) + 0.34 * high * Math.exp(-t * (35 + 15 * v));
  };
}
function tone(voice, midi, duration, offset) {
  const hz = midiHz(midi);
  return t => {
    const phase = tau * hz * t;
    const attack = voice === 'Air' ? .19 : voice === 'Bass' ? .012 : .006;
    const envelope = Math.min(1, t / attack, (duration - t) / (voice === 'Air' ? .30 : .085));
    switch (voice) {
      case 'Glass': return envelope * (Math.sin(phase) + 0.38 * Math.exp(-9 * t) * Math.sin(phase * 2.013) +
        .19 * Math.exp(-15 * t) * Math.sin(phase * 4.12)) * Math.exp(-2.2 * t);
      case 'Reed': return envelope * (Math.sin(phase + .36 * Math.sin(tau * 5.2 * t + offset)) +
        .23 * Math.sin(2 * phase) + .17 * Math.sin(3 * phase)) * (.86 + .14 * Math.sin(tau * 1.8 * t));
      case 'Tape': return envelope * (Math.sin(phase + .17 * Math.sin(tau * 4.5 * t)) +
        .22 * Math.sin(phase * 1.005 + offset) + .26 * Math.sin(2 * phase)) * Math.exp(-1.3 * t);
      case 'Wire': return envelope * (Math.sin(phase) + .28 * Math.sin(phase * 2.01) + .25 * Math.sin(3 * phase) +
        .14 * Math.sin(5 * phase) * Math.exp(-6 * t)) * Math.exp(-3.1 * t);
      case 'Bass': return envelope * Math.tanh(1.1 * (Math.sin(phase) +
        .35 * Math.exp(-3.6 * t) * Math.sin(2 * phase) + .12 * Math.sin(3 * phase)));
      default: return envelope * (.68 * Math.sin(phase + .42 * Math.sin(tau * 2.2 * t + offset)) +
        .34 * Math.sin(phase * 1.003 + offset) + .19 * Math.sin(2 * phase));
    }
  };
}

await mkdir(bank, { recursive: true });
async function save(name, file, data, fields) {
  await writeFile(path.join(bank, file), data);
  manifest.push({ file, name, license: 'CC0-1.0', licenseUrl: cc0, sha256: hash(data), ...fields });
}
async function generated(name, group, kind, channels, recipe, fields = {}) {
  const file = 'vt-' + name.toLowerCase().replace(/[^a-z0-9]+/g, '-') + '.wav';
  await save(name, file, encode(channels, fields.category === 'drums' && kind === 'shot' ? .79 : .69), {
    author: 'V Takt project', source: original, sourceUrl: 'tools/bank.mjs', generation: { sampleRate: rate, ...recipe },
    group, kind, ...fields,
  });
}

const drumVariants = {
  Kick: ['Paper', 'Punch', 'Mellow', 'Pulse', 'Tunnel', 'Boom', 'Rounded', 'Sub'],
  Snare: ['Wire', 'Brush', 'Chrome', 'Crack', 'Rattle', 'Dust', 'Dry'],
  Clap: ['Tight', 'Glass', 'Twin', 'Wide', 'Grain', 'Room'],
  Hat: ['Short', 'Tin', 'Closed', 'Alloy', 'Half', 'Steam', 'Open'],
  Perc: ['Pebble', 'Wood', 'Hollow', 'Block', 'Bowl', 'Coin', 'Tube', 'Spark'],
};
for (const [role, names] of Object.entries(drumVariants)) {
  for (const [variation, name] of names.entries()) {
    const duration = role === 'Kick' ? .24 + variation * .055 : role === 'Hat' ? .12 + variation * .058 : .24 + variation * .019;
    const channels = audio(duration);
    const seed = name.charCodeAt(0) * 191 + variation * 1031;
    add(channels, 0, duration, .5, drum(role, variation, seed));
    await generated(name + ' ' + role, role.toLowerCase() + '-' + Math.floor(variation / 2), 'shot', channels,
      { type: 'synth drum', role, variation, seed, duration }, { category: 'drums', tags: 'electronic ' + role.toLowerCase() });
  }
}

for (const [index, voice] of ['Glass', 'Reed', 'Tape', 'Wire', 'Air', 'Bass'].entries()) {
  for (const note of voice === 'Bass' ? ['C2', 'D2', 'F#2', 'A1', 'E2', 'Bb1'] : ['C4', 'E4', 'A3']) {
    const duration = voice === 'Air' ? 2.4 : 1.3;
    const channels = audio(duration);
    const midi = noteNumber(note);
    add(channels, 0, duration, .45, tone(voice, midi, duration, index));
    await generated(voice + ' Note ' + (note.includes('#') ? note.replace('#', ' sharp ') : note), 'note-' + voice, 'shot', channels,
      { type: 'synth note', voice, midi, duration, offset: index }, {
        category: voice === 'Bass' ? 'bass' : 'melody', rootMidi: midi, tags: voice.toLowerCase() + ' playable note',
      });
  }
}

const melodyNames = [
  'After Rain', 'Glass Arcade', 'Inner Compass', 'Faint Circuit', 'Room Tone', 'First Light',
  'Late Platform', 'Side Street', 'Slipstream', 'Soft Amber', 'Night Bus', 'Paper Kite',
  'High Windows', 'Static Bloom', 'Sunday Drive', 'Open Water', 'Corner Light', 'Silver Lane',
  'Night Swim', 'Low Orbit', 'Still Air', 'Sideband', 'Quiet Frame', 'New Avenue',
];
const tempos = [74, 82, 87, 94, 99, 103, 108, 112, 116, 121, 124, 128, 132, 136, 140, 142, 148, 153, 158, 165, 172, 92, 126, 118];
const scaleMajor = [0, 2, 4, 5, 7, 9, 11], scaleMinor = [0, 2, 3, 5, 7, 8, 10];
const chordDegree = [[0, 4, 5, 3], [0, 5, 2, 6], [0, 3, 5, 4], [0, 0, 3, 4], [0, 5, 3, 0], [0, 2, 3, 4]];
const rhythmic = [[0, .5, 1.5, 2.25, 3], [0, .75, 1.5, 2.5, 3.5], [0, 1.5, 2, 3], [0, 1, 1.75, 2.75], [0, .5, 1, 2.5, 3.25]];
for (let i = 0; i < melodyNames.length + 14; i++) {
  const bass = i >= melodyNames.length;
  const mode = i % 4 === 1 || i % 4 === 2 ? 'major' : 'minor';
  const voice = bass ? 'Bass' : ['Glass', 'Reed', 'Tape', 'Wire', 'Air'][i % 5];
  const scale = mode === 'major' ? scaleMajor : scaleMinor;
  const rootPitch = (7 * i + 5 * Math.floor(i / 6) + 1) % 12;
  const bpm = tempos[i % tempos.length];
  const beats = (i % 5 === 1 ? 2 : 4) * 4;
  const beat = 60 / bpm;
  const channels = audio(beats * beat);
  const progression = chordDegree[i % chordDegree.length];
  const rhythm = rhythmic[i % rhythmic.length];
  const randomNote = random(669811 + i * 311);
  for (let bar = 0; bar < beats / 4; bar++) {
    const shift = progression[bar];
    const chord = [0, 2, 4, i % 4 === 0 ? 6 : 4];
    const play = (position, degree, length, pan, gain, octave = 0) => {
      const pitch = (bass ? 36 : 60) + rootPitch + scale[degree % 7] + 12 * Math.floor(degree / 7) + octave * 12;
      add(channels, position * beat, length * beat, pan, tone(voice, pitch, length * beat, i * .77), gain, true);
    };
    if (voice === 'Air' || voice === 'Tape' && i % 2 === 0) {
      for (const [offset, degree] of chord.entries()) play(bar * 4, shift + degree, 4, .27 + offset * .15, .38);
    } else {
      for (const [n, at] of rhythm.entries()) {
        const degree = bass ? shift + (n === rhythm.length - 1 && i % 3 === 0 ? 4 : 0)
          : shift + chord[n === 0 ? 0 : (n + Math.floor((randomNote() + 1) * 2)) % chord.length];
        play(bar * 4 + at, degree, (rhythm[n + 1] ?? 4) - at > .8 ? .75 : .44,
          bass ? .5 : .35 + (n % 3) * .15, n ? .75 : 1, !bass && n === 3 && i % 3 === 0 ? 1 : 0);
      }
    }
  }
  const name = bass ? ['Slow Current', 'Half Step', 'Step Well', 'Low Circuit', 'Low Tide', 'Warm Floor', 'Soft Motor',
    'Underpass', 'Bend Point', 'Metro Sub', 'Night Engine', 'Split Rail', 'Rising Floor', 'Deep Meter'][i - melodyNames.length] : melodyNames[i];
  await generated(name, 'phrase-' + voice, 'loop', channels, {
    type: 'original sequence', voice, index: i, progression, rhythm, bpm, beats, root: rootPitch, mode,
    seed: 669811 + i * 311,
  }, { category: bass ? 'bass' : 'melody', bpm, beats, key: rootPitch, mode, tags: (bass ? 'bass' : voice.toLowerCase()) + ' tonal progression' });
}

const beatsNames = ['Dry Pocket', 'Club Grid', 'Soft Break', 'Half Life', 'Broken Steps', 'Backroom', 'Snap Kit', 'Sand Shuffle',
  'Tight Four', 'Slow Motion', 'Copper Funk', 'Odd Pocket', 'Lifted Beat', 'Night Break', 'After Hours', 'Double Edge', 'Slow House', 'Wave Ride'];
const kickGrids = [[0, 1, 2, 3], [0, 1.5, 2.75], [0, .75, 2, 3.25], [0, 2.5], [0, 1.75, 2.5, 3.75], [0, 1.25, 2, 3.5]];
for (const [i, name] of beatsNames.entries()) {
  const bpm = [82, 124, 99, 142, 128, 110, 150, 94, 128, 80, 105, 117, 132, 172, 138, 158, 116, 162][i];
  const count = i % 3 === 2 ? 4 : 2;
  const beat = 60 / bpm;
  const channels = audio(count * 4 * beat);
  const noise = random(9246 + i * 76);
  const hit = (bar, at, role, gain, pan, variation = i % 7) => {
    const length = role === 'Hat' ? .09 + variation * .025 : .32 + variation * .017;
    add(channels, (bar * 4 + at) * beat, length, pan,
      drum(role, variation, (noise() * 2000000) | 0), gain, true);
  };
  for (let bar = 0; bar < count; bar++) {
    for (const at of kickGrids[i % kickGrids.length]) hit(bar, at, 'Kick', 1, .5);
    for (const at of i % 4 === 3 ? [2] : [1, 3]) hit(bar, at, i % 3 === 1 ? 'Clap' : 'Snare', .74, .5);
    for (let j = 0; j < (i % 4 === 2 ? 16 : 8); j++) {
      const high = i % 4 === 2;
      const at = j / (high ? 4 : 2) + (j % 2 ? .02 * (i % 4) : 0);
      hit(bar, at, 'Hat', j % (high ? 4 : 2) ? .26 : .4, j % 2 ? .67 : .35);
    }
    if (i % 3 !== 0) hit(bar, bar % 2 ? 3.75 : 1.75, 'Perc', .47, .59);
  }
  await generated(name, 'beat-' + (i % kickGrids.length), 'loop', channels, { type: 'original drum sequence', index: i,
    bpm, bars: count, kick: kickGrids[i % kickGrids.length], seed: 9246 + i * 76 },
  { bpm, beats: count * 4, category: 'drums', tags: 'drum kit groove ' + (i % 4 === 3 ? 'halftime' : 'electronic') });
}

for (const [i, name] of ['Cloud Room', 'Transmission Bed', 'Polar Air', 'Coil Floor', 'Hot Glass', 'Low Wind', 'Spinning Dust',
  'Open Dusk', 'Broken Halo', 'Tape Shadow', 'Bright Drift', 'Deep Windows', 'White Rise', 'Spark Up', 'Air Sweep', 'Grain Lift',
  'Sub Drop', 'Cloth Hit', 'Magnet Fall', 'Static Tail', 'Relay Hit', 'Shallow Fall'].entries()) {
  const texture = i < 12;
  const duration = texture ? 4.1 + (i % 4) * 1.1 : 1.1 + (i % 4) * .82;
  const seed = 89182 + i * 199;
  const channels = audio(duration);
  for (let c = 0; c < 2; c++) {
    const noise = random(seed + c * 761);
    let low = 0, mid = 0, phase = 0;
    const render = t => {
      const x = t / duration, white = noise();
      low += (.005 + .14 * x ** 2) * (white - low);
      mid += (.11 + (i % 3) * .13) * (white - mid);
      phase += tau * (i < 16 ? 47 + x ** 2 * (120 + i * 35) : 28 + (1 - x) ** 3 * (150 + i * 9)) / rate;
      if (texture) return Math.sin(Math.PI * x) ** .55 * ((.35 + .21 * Math.sin(tau * (.22 + .02 * i) * t + c)) * low +
        .06 * Math.sin(tau * (61 + i * 3.2 + c * .13) * t) + .055 * (mid - low));
      return (i < 16 ? x ** 1.7 : Math.exp(-5 * x)) *
        (.18 * Math.sin(phase) + .14 * Math.sin(phase * (1.84 + i * .023)) + .61 * (i % 2 === 0 ? mid : mid - low));
    };
    for (let frame = 0; frame < channels[c].length; frame++) {
      const fade = Math.min(1, frame / 120, (channels[c].length - 1 - frame) / 250);
      channels[c][frame] = render(frame / rate) * fade;
    }
  }
  await generated(name, texture ? 'air-' + i % 4 : 'fx-' + (i < 16 ? 'rise' : 'impact'), texture ? 'texture' : 'shot', channels,
    { type: texture ? 'filtered texture' : 'synth transition', index: i, duration, seed },
    { category: texture ? 'texture' : 'fx', tags: texture ? 'atmosphere filtered air' : i < 16 ? 'transition riser' : 'transition impact' });
}

const recordings = [];
const vcsl = 'sgossner/VCSL';
const vcslRevision = 'c1ea7bcc3c7309650ab0da9d15c9cd1fbc4a4c7e';
const virtuosity = 'sfzinstruments/virtuosity_drums';
const virtuosityRevision = '9f04cf9a734527edfbb0a4eee1f674e45bbf71bc';
function vcslNote(name, note, location, author = 'Versilian Studios and VCSL contributors') {
  recordings.push({ repo: vcsl, revision: vcslRevision, location, name: name + ' ' + note, source: 'VCSL', author,
    category: 'melody', group: name, rootMidi: noteNumber(note), tags: 'acoustic instrument note ' + name.toLowerCase() });
}
for (const note of ['C4', 'E4', 'F#4', 'C5', 'E5']) vcslNote('Steinway', note,
  'Chordophones/Zithers/Grand Piano, Steinway B/NoSus/JHPiano_NoSus_Close_' + note + '_vl2_rr1.wav');
for (const [note, stem] of [['B3', 'B3_k12'], ['F#4', 'F#4_k14'], ['A4', 'A4_k1'], ['D#4', 'D#4_k13']]) {
  vcslNote('Kenya Kalimba', note.replace('D#', 'Eb'),
    'Idiophones/Plucked Idiophones/Kalimba, Kenya/Mbira6_Normal_MainSpirit_' + stem + '_vl3_rr2.wav');
}
for (const note of ['C4', 'G4']) vcslNote('Marimba', note,
  'Idiophones/Struck Idiophones/Marimba/Marimba_hit_Outrigger_' + note + '_med_01.wav');
for (const note of ['G4', 'C5']) vcslNote('Glockenspiel', note,
  'Idiophones/Struck Idiophones/Glockenspiel/glock_medium_' + note + '_01.wav');
for (const [name, location] of [
  ['Jazz Kick Open', 'kickmic/kick/kickmic_kick_snoff_vl4_rr1'],
  ['Jazz Kick Tight', 'kickmic/kick/kickmic_kick_snon_vl2_rr1'],
  ['Jazz Snare Center', 'snaremic/snare/snaremic_snare_center_vl13'],
  ['Jazz Snare Edge', 'snaremic/snare/snaremic_snare_offcenter_vl9'],
  ['Jazz Snare Crossstick', 'snaremic/snare/snaremic_snare_crossstick_vl9'],
  ['Jazz Snare Flam', 'snaremic/snare/snaremic_snare_flam_vl9'],
  ['Jazz Snare Muted', 'snaremic/snare/snaremic_snare_muted_vl9'],
  ['Jazz Snare Rimshot', 'snaremic/snare/snaremic_snare_rimshot_vl5'],
  ['Jazz Hat Closed', 'oh/hh/oh_hh_closed_vl4_rr1'],
  ['Jazz Hat Open', 'mid/hh/mid_hh_open_vl4_rr1'],
  ['Jazz Hat Pedal', 'mid/hh/mid_hh_pedal_vl3_rr1'],
  ['Jazz Crash', 'oh/crash/oh_crash_crash_vl2_rr1'],
  ['Jazz Ride Bell', 'mid/ride/mid_ride_bell_vl3_rr1'],
  ['Jazz High Tom', 'snaremic/htom/snaremic_htom_center_vl9'],
  ['Jazz Floor Tom', 'snaremic/ltom/snaremic_ltom_center_vl9'],
]) recordings.push({ repo: virtuosity, revision: virtuosityRevision, name,
  location: 'Samples/' + location + '.flac', source: 'Virtuosity Drums',
  author: 'Versilian Studios and Karoryfer Samples; performance by Austin McMahon', category: 'drums',
  group: name.split(' ').slice(0, 2).join(' '), tags: 'acoustic jazz ' + name.toLowerCase() });

async function loadRecording({ repo, revision, location, ...fields }) {
  const file = fields.source === 'VCSL' ? 'vcsl-' + fields.name.replaceAll(' ', '-').replaceAll('#', 's') + '.wav'
    : fields.name.replaceAll(' ', '-').toLowerCase() + '.flac';
  const suffix = location.split('/').map(encodeURIComponent).join('/');
  const sourceUrl = 'https://github.com/' + repo + '/blob/' + revision + '/' + suffix;
  let bytes;
  try { bytes = await readFile(path.join(bank, file)); }
  catch (error) {
    if (error.code !== 'ENOENT') throw error;
    const url = 'https://raw.githubusercontent.com/' + repo + '/' + revision + '/' + suffix;
    for (let attempt = 0; attempt < 3; attempt++) {
      try {
        const response = await fetch(url, { signal: AbortSignal.timeout(25000) });
        if (!response.ok) throw new Error(response.status + ' ' + url);
        bytes = Buffer.from(await response.arrayBuffer());
        break;
      } catch (failure) { if (attempt === 2) throw failure; }
    }
  }
  if (!['RIFF', 'fLaC'].includes(bytes.subarray(0, 4).toString('ascii'))) throw new Error('Invalid audio: ' + sourceUrl);
  await save(fields.name, file, bytes, { ...fields, kind: 'shot', sourceUrl, upstreamRevision: revision });
}

const collected = await Promise.allSettled(recordings.map(recording => loadRecording(recording)));
const failures = collected.filter(result => result.status === 'rejected');
if (failures.length) throw new AggregateError(failures.map(item => item.reason), 'Starter bank incomplete');
manifest.sort((a, b) => a.file.localeCompare(b.file, 'en'));
await writeFile(path.join(bank, 'manifest.json'), JSON.stringify({ schema: 1, samples: manifest }, null, 2) + '\n');
console.log('Verified and staged ' + manifest.length + ' bank entries.');
