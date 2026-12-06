// LAN dev server for the Legends Ultimate cabinet (pairs with tools/alu/loader.cpp).
//
//   npm run alu:lan
//
// - UDP 8767: answers the cabinet's "XTAXI?" broadcast so it can find this PC
// - HTTP 8765: GET /core serves the newest build/alu/xmas_taxi_libretro.so (npm run alu)
// - TCP 8766: receives the game's log live; written to build/alu/lan-log.txt (current
//   session) and build/alu/lan-logs/<time>.txt (archive)
//
// Workflow: npm run alu, then quit and relaunch the game on the cabinet. No USB stick swaps.
const http = require('http');
const net = require('net');
const dgram = require('dgram');
const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');
const OUT = path.join(ROOT, 'build', 'alu');
const CORE = path.join(OUT, 'xmas_taxi_libretro.so');
const LOGDIR = path.join(OUT, 'lan-logs');
const HTTP_PORT = 8765, LOG_PORT = 8766, DISCOVER_PORT = 8767;

let lastCoreAt = 0;
const stamp = () => new Date().toISOString().replace(/[:.]/g, '-').slice(0, 19);
const say = (...a) => console.log(`[lan ${new Date().toLocaleTimeString()}]`, ...a);
fs.mkdirSync(LOGDIR, { recursive: true });

// --- discovery
const udp = dgram.createSocket({ type: 'udp4', reuseAddr: true });
udp.on('message', (msg, rinfo) => {
  if (msg.toString().startsWith('XTAXI?')) {
    say(`discovery from ${rinfo.address}`);
    udp.send(`XTAXI ${HTTP_PORT}`, rinfo.port, rinfo.address);
  }
});
udp.on('error', (e) => say('udp error', e.message));
udp.bind(DISCOVER_PORT, '0.0.0.0', () => say(`discovery on udp ${DISCOVER_PORT}`));

// --- core download
http
  .createServer((req, res) => {
    if (req.url === '/core') {
      fs.stat(CORE, (err, st) => {
        if (err) { res.writeHead(404); res.end('no core built'); say('core requested but not built'); return; }
        lastCoreAt = Date.now();
        say(`core -> ${req.socket.remoteAddress} (${st.size} bytes, built ${st.mtime.toLocaleTimeString()})`);
        res.writeHead(200, { 'Content-Type': 'application/octet-stream', 'Content-Length': st.size });
        fs.createReadStream(CORE).pipe(res);
      });
    } else if (req.url === '/ping') {
      res.end('xmas-taxi lan server\n');
    } else {
      res.writeHead(404); res.end();
    }
  })
  .listen(HTTP_PORT, '0.0.0.0', () => say(`core server on http ${HTTP_PORT}`));

// --- live log
net
  .createServer((sock) => {
    const name = stamp();
    const live = fs.createWriteStream(path.join(OUT, 'lan-log.txt'));
    const arch = fs.createWriteStream(path.join(LOGDIR, `${name}.txt`));
    say(`log stream from ${sock.remoteAddress} -> build/alu/lan-log.txt`);
    let pending = '';
    const t0 = Date.now();
    const head = `=== log opened ${new Date().toLocaleTimeString()}${lastCoreAt ? `, ${((t0 - lastCoreAt) / 1000).toFixed(1)} s after the core was sent` : ''} ===\n`;
    live.write(head);
    arch.write(head);
    sock.on('data', (d) => {
      // every line is stamped with its arrival time (seconds since the log opened);
      // the interesting ones are echoed to the console
      pending += d.toString('utf8');
      const lines = pending.split('\n');
      pending = lines.pop();
      const t = `[${((Date.now() - t0) / 1000).toFixed(1).padStart(6)}] `;
      const out = lines.map((l) => t + l + '\n').join('');
      live.write(out);
      arch.write(out);
      for (const l of lines) if (/^\[(bench|perf|loader|app|fbo|world|stage)\]|CRASH|#\d+ 0x/.test(l)) console.log('  ' + l);
    });
    sock.on('close', () => { say('log stream closed (game exited)'); live.end(); arch.end(); });
    sock.on('error', () => {});
  })
  .listen(LOG_PORT, '0.0.0.0', () => say(`log receiver on tcp ${LOG_PORT}`));
