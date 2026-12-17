// Dev loop: serve build/web, watch src/ + web/, rebuild in a warm Docker
// container (emscripten/emsdk), and live-reload the browser on success.
//   node tools/dev.mjs          -> http://localhost:8080
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const out = path.join(root, 'build', 'web');
const PORT = Number(process.env.PORT || 8080);
const CONTAINER = 'xmas-taxi-emsdk';
const debug = process.argv.includes('--debug');

function sh(cmd, args, opts = {}) { return spawnSync(cmd, args, { stdio: 'pipe', encoding: 'utf8', ...opts }); }

// ---- warm build container (keeps emscripten cache + avoids container startup each build)
function ensureContainer() {
  const hostPath = root.replace(/\\/g, '/');
  // also recreate it when /src is mounted from somewhere else (e.g. the repo was moved or renamed)
  const st = sh('docker', ['inspect', '-f', '{{.State.Running}}|{{range .Mounts}}{{if eq .Destination "/src"}}{{.Source}}{{end}}{{end}}', CONTAINER],
    { env: { ...process.env, MSYS_NO_PATHCONV: '1' } });
  const [running, mounted = ''] = st.stdout.trim().split('|');
  const sameDir = mounted.replace(/\\/g, '/').toLowerCase() === hostPath.toLowerCase();
  if (st.status === 0 && running === 'true' && sameDir) return;
  if (st.status === 0) {
    if (!sameDir) console.log(`[build] container mounts ${mounted || '(nothing)'}, recreating for ${hostPath}`);
    sh('docker', ['rm', '-f', CONTAINER]);
  }
  const r = sh('docker', ['run', '-d', '--name', CONTAINER, '-v', `${hostPath}:/src`, '-v', 'xmas-emcache:/emsdk/upstream/emscripten/cache',
    '-w', '/src', 'emscripten/emsdk', 'sleep', 'infinity'], { env: { ...process.env, MSYS_NO_PATHCONV: '1' } });
  if (r.status !== 0) { console.error(r.stderr); process.exit(1); }
}

let building = false, again = false;
const clients = new Set();
function build() {
  if (building) { again = true; return; }
  building = true;
  const t0 = Date.now();
  process.stdout.write('\x1b[36m[build]\x1b[0m compiling... ');
  const p = spawn('docker', ['exec', CONTAINER, 'sh', 'tools/build_web.sh', ...(debug ? ['debug'] : [])], { stdio: 'pipe' });
  let log = '';
  p.stdout.on('data', d => log += d);
  p.stderr.on('data', d => log += d);
  p.on('close', code => {
    building = false;
    const lines = log.split('\n').filter(l => l && !/binaryen version|^cache:|ports:INFO|system_libs/.test(l));
    if (code === 0) {
      console.log(`\x1b[32mok\x1b[0m (${((Date.now() - t0) / 1000).toFixed(1)}s) -> reloading ${clients.size} tab(s)`);
      for (const res of clients) res.write('data: reload\n\n');
    } else {
      console.log('\x1b[31mFAILED\x1b[0m');
      console.log(lines.join('\n'));
    }
    if (again) { again = false; build(); }
  });
}

// ---- watcher
let timer = null;
for (const dir of ['src', 'web']) {
  fs.watch(path.join(root, dir), { recursive: true }, (_e, f) => {
    if (!f || f.endsWith('~')) return;
    clearTimeout(timer);
    timer = setTimeout(build, 150);
  });
}

// ---- static server + SSE reload channel
const types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.data': 'application/octet-stream' };
http.createServer((req, res) => {
  const url = decodeURIComponent(req.url.split('?')[0]);
  if (url === '/__reload') {
    res.writeHead(200, { 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-cache', Connection: 'keep-alive' });
    res.write(': hi\n\n');
    clients.add(res);
    req.on('close', () => clients.delete(res));
    return;
  }
  const file = path.normalize(path.join(out, url === '/' ? 'index.html' : url));
  if (!file.startsWith(out)) { res.writeHead(403); res.end(); return; }
  fs.readFile(file, (err, data) => {
    if (err) { res.writeHead(404); res.end('not found'); return; }
    res.writeHead(200, { 'Content-Type': types[path.extname(file)] || 'application/octet-stream', 'Cache-Control': 'no-store' });
    res.end(data);
  });
}).listen(PORT, () => console.log(`\x1b[33mJingle Rush dev server:\x1b[0m http://localhost:${PORT}  (edit src/ to rebuild + reload)`));

ensureContainer();
build();
