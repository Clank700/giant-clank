// Headless, muted, no-card test run of the mod on Ratchet & Clank (PAL) with a build of the OpenRAC port.
//   node tools/run.cjs <tag> [--level N] [--frames F] [--press SPEC] [--shot EVERY[:FROM]] [--settings K=V,...] [--env K=V ...]
// Makes ../runs/<tag>-<time>/ next to the repository (a fresh LOCALAPPDATA, a copy of the mod, run.log, exit.json).
// Never touches a memory card (--no-card) and never writes the game's data folder.
// Environment: OPENRAC_EXE (the port's openrac-rac1-<disc>.exe), OPENRAC_DATA (the launcher's active/rac1/data),
// MOD_SETTINGS (JSON object of mod settings). OPENRAC_PRESS="START:END:BUTTONS,..." scripts the pad (port docs).
const cp = require('node:child_process'), fs = require('node:fs'), path = require('node:path');
const repo = path.resolve(__dirname, '..');
const a = process.argv.slice(2); const tag = a.shift() || 'test';
const o = { level: '1', frames: '1200', press: '', shot: '', disc: 'pal', env: {}, settings: '', pkg: '' };
for (let i = 0; i < a.length; i++) {
  const k = a[i];
  if (k === '--env') { const [n, ...v] = a[++i].split('='); o.env[n] = v.join('='); }
  else o[k.replace(/^--/, '')] = a[++i];
}
const exe = process.env.OPENRAC_EXE;
if (!exe) { console.error('set OPENRAC_EXE to a port build (openrac-rac1-' + o.disc + '.exe); OPENRAC_DATA to the launcher active/rac1/data folder'); process.exit(2); }
const data = process.env.OPENRAC_DATA || path.join(process.env.USERPROFILE || '', 'OpenRAC/active/rac1/data');
const runs = path.resolve(repo, '../runs');
const dir = path.join(runs, tag + '-' + Date.now());
fs.mkdirSync(path.join(dir, 'localappdata/openrac'), { recursive: true });
const pdir = path.join(dir, 'plugins/giant-clank');
const pkg = path.resolve(repo, o.pkg || 'build/package/giant_clank');   // --pkg build-rel/package/giant_clank tests a release build
fs.mkdirSync(path.join(pdir, 'lib/windows-x86_64'), { recursive: true });
fs.copyFileSync(path.join(pkg, 'openrac-mod.json'), path.join(pdir, 'openrac-mod.json'));
fs.copyFileSync(path.join(pkg, 'lib/windows-x86_64/giant_clank.dll'), path.join(pdir, 'lib/windows-x86_64/giant_clank.dll'));
// --gc <dir>: the mod's gc/ folder (the derived parts and the baked scenes) is a junction to <dir>, kept between runs (a second run finds the baked stamp)
if (o.gc) { fs.mkdirSync(path.resolve(o.gc), { recursive: true }); fs.symlinkSync(path.resolve(o.gc), path.join(pdir, 'gc'), 'junction'); }
// The mod derives its parts itself from the player data (GC_DATA_DIR points it at the launcher data folder here).
process.env.GC_DATA_DIR = data;
const settings = o.settings ? Object.fromEntries(o.settings.split(',').map(s => { const [k, ...v] = s.split('='); const t = v.join('='); return [k, t === 'true' ? true : t === 'false' ? false : isNaN(Number(t)) ? t : Number(t)]; })) : {};
fs.writeFileSync(path.join(dir, 'plugins/plugins.json'), JSON.stringify({ format: 1, mods: [{ id: 'giant-clank', enabled: o.nomod ? false : true, settings }] }, null, 2));
const ini = path.join(dir, 'settings-muted.ini');
fs.writeFileSync(ini, 'display_mode = windowed\nvolume = 0\ngame_music_volume = 0\ngame_sound_volume = 0\nmute_unfocused = 0\n');
const env = { ...process.env, LOCALAPPDATA: path.join(dir, 'localappdata'), SDL_AUDIO_DRIVER: 'dummy', OPENRAC_HIDDEN: '1', OPENRAC_UNCAPPED: '1', OPENRAC_DIRECT: '1' };
if (o.press) env.OPENRAC_PRESS = o.press;
if (o.shot) { const [e, f] = o.shot.split(':'); env.OPENRAC_SHOT = e + ':' + path.join(dir, 'shot-'); if (f) env.OPENRAC_SHOT_FROM = f; }
Object.assign(env, o.env);
const fd = fs.openSync(path.join(dir, 'run.log'), 'w');
let cardArgs = ['--no-card'];
// --card <file>: a COPY of that memory card is used (the original is never touched); the run then loads that save's progress
if (o.card) { const dst = path.join(dir, 'card'); fs.cpSync(path.resolve(o.card), dst, { recursive: true }); cardArgs = ['--cards', dst]; }
const args = ['--data', data, ...cardArgs, '--window', '--settings', ini, '--plugins', path.join(dir, 'plugins/plugins.json'), '--skip-movies', ...(o.level === '-' ? [] : ['--level', String(o.level)]), '--frames', String(o.frames)];   // --level - : the game's own start (the main menu)
const p = cp.spawn(exe, args, { cwd: dir, env, stdio: ['ignore', fd, fd], windowsHide: true });
p.on('exit', (code, sig) => { fs.writeFileSync(path.join(dir, 'exit.json'), JSON.stringify({ code, sig })); fs.closeSync(fd); console.log(dir, 'exit', code, sig); });
console.log('started', dir);
