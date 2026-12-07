// Interactive (visible, audible) play session with a build of the mod: node tools/play.cjs <pal|ntsc> [--level N | --menu] [--card DIR] [--pkg build-rel/package/giant_clank] [--owned] [--bolts]
// --card DIR: a COPY of that memory-card folder is used (your own save; the original is never written). --menu: start at the game's title menu. --bolts: developer bolts (dev package).
// Fresh LOCALAPPDATA, no memory card (nothing of yours is touched), the mod's derived data kept in ../runs/gc-<disc> between sessions.
// OPENRAC_EXE / OPENRAC_DATA as for run.cjs; the hero gets all weapons and 500,000 bolts so the vendor can be tested.
const cp = require('node:child_process'), fs = require('node:fs'), path = require('node:path');
const repo = path.resolve(__dirname, '..');
const a = process.argv.slice(2); const disc = a.shift() || 'pal';
const o = { level: '1', pkg: 'build-rel/package/giant_clank' };
for (let i = 0; i < a.length; i++) { if (a[i] === '--owned') o.owned = true; else if (a[i] === '--menu') o.menu = true; else if (a[i] === '--bolts') o.bolts = true; else if (a[i] === '--persuader') o.persuader = true; else o[a[i].replace(/^--/, '')] = a[++i]; }
const port = path.join(process.env.OPENRAC_PORT_DIR || path.resolve(repo, '../openrac/port/build/release'), 'openrac-rac1-' + disc + '.exe');   // OPENRAC_PORT_DIR: the folder of the port's exes
const data = disc === 'ntsc' ? (process.env.OPENRAC_NTSC_DATA || '') : path.join(process.env.USERPROFILE, 'OpenRAC/active/rac1/data');
const runs = path.resolve(repo, '../runs'); const dir = path.join(runs, 'play-' + disc + '-' + Date.now());
fs.mkdirSync(path.join(dir, 'localappdata/openrac'), { recursive: true });
const pdir = path.join(dir, 'plugins/giant-clank'); const pkg = path.resolve(repo, o.pkg);
fs.mkdirSync(path.join(pdir, 'lib/windows-x86_64'), { recursive: true });
fs.copyFileSync(path.join(pkg, 'openrac-mod.json'), path.join(pdir, 'openrac-mod.json'));
fs.copyFileSync(path.join(pkg, 'lib/windows-x86_64/giant_clank.dll'), path.join(pdir, 'lib/windows-x86_64/giant_clank.dll'));
const gc = path.join(runs, 'gc-' + disc); fs.mkdirSync(gc, { recursive: true }); fs.symlinkSync(gc, path.join(pdir, 'gc'), 'junction');
process.env.GC_DATA_DIR = data;
fs.writeFileSync(path.join(dir, 'plugins/plugins.json'), JSON.stringify({ format: 1, mods: [{ id: 'giant-clank', enabled: true, settings: {} }] }, null, 2));
fs.writeFileSync(path.join(dir, 'settings.ini'), 'display_mode = windowed\n');
const env = { ...process.env, LOCALAPPDATA: path.join(dir, 'localappdata'), OPENRAC_DIRECT: '1', ...(o.card ? {} : { OPENRAC_GIVE: 'all' }) };
if (o.bolts) env.GC_DEBUG_BOLTS = '1';
if (o.persuader) env.GC_DEBUG_PERSUADER = '1';
if (o.owned) { env.GC_OWNED = '1'; env.GC_DEBUG_GIVE = '1'; }
const fd = fs.openSync(path.join(dir, 'run.log'), 'w');
let cardArgs = ['--no-card'];
if (o.card) { const dst = path.join(dir, 'card'); fs.cpSync(path.resolve(o.card), dst, { recursive: true }); cardArgs = ['--cards', dst]; }
const args = ['--data', data, ...cardArgs, '--window', '--settings', path.join(dir, 'settings.ini'), '--plugins', path.join(dir, 'plugins/plugins.json'), ...(o.menu ? [] : ['--level', String(o.level)])];
const p = cp.spawn(port, args, { cwd: dir, env, stdio: ['ignore', fd, fd], detached: true, windowsHide: false });
p.unref(); console.log('started', disc, 'pid', p.pid, dir);
