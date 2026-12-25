const http = require('http'), fs = require('fs'), path = require('path'), os = require('os');
const { spawn } = require('child_process');

const [dir, timeout, chrome, ...args] = process.argv.slice(2);

// tests/main.cpp runs the whole suite for an argument it can't read, so refuse those here
const filter = /^--(suite=.+|test=[^.]+\..+)$/;
if (!chrome || !(Number(timeout) > 0) || args.length > 1 || !args.every(a => filter.test(a))) {
  console.error('Usage: node run.js <dir> <timeout seconds> <chrome path> [--suite=NAME | --test=SUITE.TEST]');
  process.exit(1);
}
for (const file of ['soundcoe_tests.js', 'soundcoe_tests.wasm']) {
  if (!fs.existsSync(path.join(dir, file))) {
    console.error(`Missing ${path.join(dir, file)}`);
    process.exit(1);
  }
}

// Every printed line as its own request is too slow, so lines go in batches. The flush timer can't fire while
// tests run, so it also flushes after the last row of a testcoe grid that shows a running test (yellow R).
const page = `<!doctype html><script>
let lines = [], lastFlush = 0, rows = 0, gridRows = 0, running = false;
const post = (url, body) => { const x = new XMLHttpRequest(); x.open('POST', url, false); x.send(body); };
const flush = () => { if (lines.length) post('/log', lines.join('\\n') + '\\n'); lines = []; lastFlush = performance.now(); };
const print = line => {
  lines.push(line);
  if (line.startsWith('\\x1b[H\\x1b[J')) { gridRows = rows; rows = 0; running = false; }
  if (/\\(\\d+\\/\\d+\\)$/.test(line)) { rows++; running ||= line.includes('\\x1b[33mR'); }
  if ((running && rows === gridRows) || performance.now() - lastFlush > 500) flush();
};
const done = code => { flush(); post('/exit', String(code)); };
const fail = error => { print('ERROR ' + error); done(1); };
window.onerror = message => fail(message);
window.onunhandledrejection = event => fail(event.reason);
// 134 is what a native abort() exits with
var Module = { arguments: ${JSON.stringify(args)}, print, printErr: print, onExit: done,
  onAbort: reason => { print('ABORT ' + reason); done(134); } };
setInterval(flush, 500);
</script><script src="soundcoe_tests.js"></script>`;

const types = { '.js': 'text/javascript', '.wasm': 'application/wasm' };
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'soundcoe-chrome-'));
let browser, finished = false;

const finish = code => {
  if (finished) return;
  finished = true;
  // The negative pid kills Chrome's child processes too
  if (browser.pid) try { process.kill(-browser.pid, 'SIGKILL'); } catch {}
  setTimeout(() => {
    fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5 });
    process.exit(code);
  }, 300);
};

const server = http.createServer((request, response) => {
  if (request.method === 'POST') {
    let body = '';
    request.on('data', data => body += data);
    request.on('end', () => {
      response.end();
      if (request.url === '/log') process.stdout.write(body);
      else finish(Number(body));
    });
    return;
  }
  if (request.url === '/') {
    response.writeHead(200, { 'Content-Type': 'text/html' });
    return response.end(page);
  }
  const file = path.join(dir, path.basename(request.url));
  if (!fs.existsSync(file)) {
    response.writeHead(404);
    return response.end();
  }
  response.writeHead(200, { 'Content-Type': types[path.extname(file)] || 'application/octet-stream' });
  response.end(fs.readFileSync(file));
});

server.listen(0, '127.0.0.1', () => {
  browser = spawn(chrome, ['--headless=new', `--user-data-dir=${profile}`, '--no-first-run',
    '--autoplay-policy=no-user-gesture-required', '--disable-audio-output', '--mute-audio',
    `http://127.0.0.1:${server.address().port}/`], { detached: true, stdio: 'ignore' });
  browser.on('error', error => {
    console.error(`Can't start Chrome: ${error.message}`);
    finish(1);
  });
  browser.on('exit', (code, signal) => {
    if (finished) return;
    console.error(`Chrome exited before the tests reported (${signal || code})`);
    finish(1);
  });
  // Chrome runs in its own process group, so Ctrl-C doesn't reach it. 130 and 143 are what a shell reports.
  process.on('SIGINT', () => finish(130));
  process.on('SIGTERM', () => finish(143));
  // 124 is what the timeout command exits with
  setTimeout(() => {
    console.log('TIMEOUT');
    finish(124);
  }, Number(timeout) * 1000);
});
