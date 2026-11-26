import { createServer } from 'node:http';
import { execFileSync, spawn } from 'node:child_process';
import { createReadStream, existsSync } from 'node:fs';
import { dirname, extname, join, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createInterface } from 'node:readline';

const root = dirname(fileURLToPath(import.meta.url));
const projectRoot = resolve(root, '..', '..');
const executable = process.env.SIXER_RPC || join(projectRoot, 'build2', process.platform === 'win32' ? 'sixer_rpc.exe' : 'sixer_rpc');
const port = Number(process.env.SIXER_GUI_PORT || 4173);
if (!Number.isInteger(port) || port < 1 || port > 65535) {
  console.error('SIXER_GUI_PORT must be between 1 and 65535');
  process.exit(1);
}
if (!existsSync(executable)) {
  console.error(`RPC executable missing: ${executable}`);
  process.exit(1);
}
const childEnv = { ...process.env };
if (process.platform === 'win32') {
  const pathKey = Object.keys(childEnv).find((key) => key.toLowerCase() === 'path') || 'Path';
  childEnv[pathKey] = ['C:\\msys64\\ucrt64\\bin', 'C:\\msys64\\usr\\bin', childEnv[pathKey] || ''].join(';');
}
const rpc = spawn(executable, [], { cwd: projectRoot, env: childEnv, stdio: ['pipe', 'pipe', 'inherit'] });
const pending = new Map();
let nextId = 1;
let rpcFailure = null;

createInterface({ input: rpc.stdout }).on('line', (line) => {
  let message;
  try { message = JSON.parse(line); } catch { return; }
  const item = pending.get(message.id);
  if (!item) return;
  clearTimeout(item.timer);
  pending.delete(message.id);
  item.resolve(message);
});

function failPending(reason) {
  rpcFailure = reason;
  for (const item of pending.values()) {
    clearTimeout(item.timer);
    item.reject(new Error(reason));
  }
  pending.clear();
}
rpc.on('error', (error) => failPending(error.message));
rpc.on('exit', (code) => failPending(`RPC process exited (${code})`));

function callRpc(method, params) {
  if (rpcFailure || !rpc.stdin.writable) return Promise.reject(new Error(rpcFailure || 'RPC process unavailable'));
  const id = nextId++;
  return new Promise((resolveCall, reject) => {
    const timer = setTimeout(() => {
      pending.delete(id);
      reject(new Error('RPC request timed out'));
    }, 30000);
    pending.set(id, { resolve: resolveCall, reject, timer });
    rpc.stdin.write(JSON.stringify({ jsonrpc: '2.0', id, method, params }) + '\n', (error) => {
      if (!error) return;
      clearTimeout(timer);
      pending.delete(id);
      reject(error);
    });
  });
}

function browseFile(kind) {
  if (process.platform !== 'win32') throw new Error('文件浏览目前仅支持 Windows');
  const title = kind === 'openocd' ? '选择 OpenOCD 可执行文件' : '选择 ELF 文件';
  const filter = kind === 'openocd' ? 'OpenOCD (*.exe)|*.exe|所有文件 (*.*)|*.*' : 'ELF 文件 (*.elf)|*.elf|所有文件 (*.*)|*.*';
  const script = [
    'Add-Type -AssemblyName System.Windows.Forms',
    "$dialog = New-Object System.Windows.Forms.OpenFileDialog",
    `$dialog.Title = '${title}'`,
    `$dialog.Filter = '${filter}'`,
    '$dialog.Multiselect = $false',
    'if ($dialog.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) { [Console]::Out.Write($dialog.FileName) }'
  ].join('; ');
  return execFileSync('powershell.exe', ['-NoProfile', '-STA', '-ExecutionPolicy', 'Bypass', '-Command', script], {
    encoding: 'utf8', timeout: 300000, windowsHide: true
  }).trim();
}

const mime = { '.html': 'text/html; charset=utf-8', '.css': 'text/css; charset=utf-8', '.js': 'text/javascript; charset=utf-8' };
const server = createServer(async (request, response) => {
  const url = new URL(request.url, `http://${request.headers.host || 'localhost'}`);
  if (request.method === 'POST' && url.pathname === '/rpc') {
    const origin = request.headers.origin;
    if ((origin && origin !== `http://127.0.0.1:${port}` && origin !== `http://localhost:${port}`) ||
        !request.headers['content-type']?.startsWith('application/json')) {
      response.writeHead(403).end();
      return;
    }
    let body = '';
    for await (const chunk of request) {
      body += chunk;
      if (body.length > 65536) {
        response.writeHead(413).end();
        return;
      }
    }
    try {
      const input = JSON.parse(body);
      if (typeof input.method !== 'string' || !/^[a-z]+\.[a-z]+$/.test(input.method)) throw new Error('Invalid method');
      const result = await callRpc(input.method, input.params || {});
      response.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
      response.end(JSON.stringify(result));
    } catch (error) {
      response.writeHead(400, { 'Content-Type': 'application/json; charset=utf-8' });
      response.end(JSON.stringify({ error: { message: error.message } }));
    }
    return;
  }
  if (request.method === 'GET' && url.pathname === '/browse') {
    const kind = url.searchParams.get('kind');
    if (kind !== 'openocd' && kind !== 'elf') {
      response.writeHead(400, { 'Content-Type': 'application/json; charset=utf-8' });
      response.end(JSON.stringify({ error: 'kind must be openocd or elf' }));
      return;
    }
    try {
      response.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
      response.end(JSON.stringify({ path: browseFile(kind) }));
    } catch (error) {
      response.writeHead(500, { 'Content-Type': 'application/json; charset=utf-8' });
      response.end(JSON.stringify({ error: error.message || '无法打开文件选择器' }));
    }
    return;
  }
  if (request.method !== 'GET') { response.writeHead(405).end(); return; }
  let asset;
  try { asset = url.pathname === '/' ? 'index.html' : decodeURIComponent(url.pathname.slice(1)); }
  catch { response.writeHead(400).end(); return; }
  const path = resolve(root, asset);
  if (!path.startsWith(root + sep) || !mime[extname(path)] || !existsSync(path)) {
    response.writeHead(404).end();
    return;
  }
  response.writeHead(200, { 'Content-Type': mime[extname(path)], 'X-Content-Type-Options': 'nosniff' });
  createReadStream(path).pipe(response);
});

server.listen(port, '127.0.0.1', () => console.log(`Sixer GUI: http://127.0.0.1:${port}`));
function shutdown() { server.close(); rpc.kill(); }
process.on('SIGINT', shutdown);
process.on('SIGTERM', shutdown);
