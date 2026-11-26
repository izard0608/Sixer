const $ = (id) => document.getElementById(id);
const app = { attached: false, state: 'detached', symbols: [], watched: [], values: new Map(), changed: new Set(), changedTimers: new Map(), busy: false, poll: null, activeTab: 'watch' };
const probePresets = { stlink: 'interface/stlink.cfg', daplink: 'interface/cmsis-dap.cfg' };
const targetPresets = { stm32f1x: 'target/stm32f1x.cfg', stm32f4x: 'target/stm32f4x.cfg', stm32h7x: 'target/stm32h7x.cfg' };
function readSaved(key, fallback) {
  try { return JSON.parse(localStorage.getItem(key) || 'null') ?? fallback; }
  catch { return fallback; }
}
const saved = readSaved('sixer-settings', {});
for (const id of ['openocd', 'elf', 'probe-preset', 'target-preset', 'configs', 'telnet-port', 'gdb-port']) {
  if (saved[id] !== undefined) $(id).value = saved[id];
}
document.documentElement.dataset.theme = localStorage.getItem('sixer-theme') ||
  (matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light');
const savedInterval = Number(localStorage.getItem('sixer-refresh-interval'));
if ([250, 500, 1000, 2000].includes(savedInterval)) $('refresh-interval').value = String(savedInterval);

async function rpc(method, params = {}) {
  const response = await fetch('/rpc', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ method, params }) });
  const data = await response.json();
  if (!response.ok || data.error) throw new Error(data.error?.message || `HTTP ${response.status}`);
  return data.result;
}
function notice(message, error = false) {
  $('notice').hidden = !message;
  $('notice').textContent = message || '';
  $('notice').classList.toggle('error', error);
}
function handleError(error) { notice(error.message || String(error), true); }
async function browsePath(kind, inputId) {
  const browseButton = $(`${kind}-browse`);
  browseButton.disabled = true;
  try {
    const response = await fetch(`/browse?kind=${encodeURIComponent(kind)}`);
    const data = await response.json();
    if (!response.ok || data.error) throw new Error(data.error || '无法打开文件选择器');
    if (data.path) { $(inputId).value = data.path; remember(); notice(''); }
  } catch (error) { handleError(error); }
  finally { browseButton.disabled = false; }
}
function setState(state, pc = '') {
  app.state = state;
  app.attached = state !== 'detached' && state !== 'error';
  const labels = { detached: '未连接', connecting: '连接中', running: '运行中', halted: '已暂停', stepping: '单步中', error: '连接错误' };
  $('target-state').textContent = labels[state] || state;
  $('pc-label').textContent = app.attached && pc && pc !== '0x0' ? `PC ${pc}` : '';
  $('state-indicator').className = 'state-indicator' + (app.attached ? ' connected' : state === 'error' ? ' error' : '');
  $('connect-button').disabled = app.attached || app.busy;
  $('disconnect-button').disabled = !app.attached || app.busy;
  $('run-button').disabled = !app.attached || app.busy || state === 'running';
  $('halt-button').disabled = !app.attached || app.busy || state === 'halted';
  $('step-button').disabled = !app.attached || app.busy || state !== 'halted';
  for (const id of ['refresh-button', 'watch-name', 'watch-add', 'symbol-search', 'register-refresh', 'memory-read', 'breakpoint-refresh', 'breakpoint-add', 'identify-button']) $(id).disabled = !app.attached || app.busy;
}
function setBusy(busy) { app.busy = busy; setState(app.state, $('pc-label').textContent.replace('PC ', '')); }
async function action(task) {
  if (app.busy) return;
  setBusy(true);
  notice('');
  try { return await task(); } catch (error) { handleError(error); if (app.state === 'connecting') setState('error'); return undefined; }
  finally { setBusy(false); }
}
function cell(text, className = '') {
  const item = document.createElement('td');
  item.textContent = String(text);
  if (className) item.className = className;
  return item;
}
function button(text, onClick, disabled = false) {
  const item = document.createElement('button');
  item.type = 'button'; item.textContent = text; item.disabled = disabled;
  item.addEventListener('click', onClick);
  return item;
}
function remember() {
  const settings = {};
  for (const id of ['openocd', 'elf', 'probe-preset', 'target-preset', 'configs', 'telnet-port', 'gdb-port']) settings[id] = $(id).value;
  localStorage.setItem('sixer-settings', JSON.stringify(settings));
}
function renderIdentification(data) {
  $('target-identification').hidden = false;
  $('identified-target').textContent = data.target || '未返回';
  $('identified-dap').textContent = data.dap || '未返回';
  $('identified-adapter').textContent = data.adapter || '未返回';
  $('identified-raw').textContent = data.raw || '无原始输出';
}
function clearIdentification() {
  $('target-identification').hidden = true;
  $('identified-target').textContent = '-';
  $('identified-dap').textContent = '-';
  $('identified-adapter').textContent = '-';
  $('identified-raw').textContent = '';
}
async function identifyTarget() {
  const data = await rpc('target.identify');
  renderIdentification(data);
  return data;
}
function renderWatch() {
  const rows = $('watch-rows'); rows.replaceChildren();
  for (const name of app.watched) {
    const symbol = app.symbols.find((item) => item.name === name);
    const snapshot = app.values.get(name);
    const row = document.createElement('tr');
    row.classList.toggle('changed', app.changed.has(name));
    row.append(cell(name, 'mono'), cell(snapshot ? (snapshot.value === undefined ? `0x${snapshot.hex}` : String(snapshot.value)) : '等待采样', 'value-cell mono'), cell(symbol?.address || '-', 'mono'), cell(symbol?.size ?? '-', 'mono'));
    const actions = cell('', 'actions'); actions.append(button('移除', () => removeWatch(name))); row.append(actions); rows.append(row);
  }
  $('watch-empty').hidden = app.watched.length > 0;
  renderSymbols();
}
function renderSymbols() {
  const query = $('symbol-search').value.trim().toLowerCase();
  const filtered = app.symbols.filter((item) => item.name.toLowerCase().includes(query));
  $('symbol-count').textContent = String(app.symbols.length);
  const list = $('symbol-list'); list.replaceChildren();
  for (const symbol of filtered.slice(0, 200)) {
    const item = button('', () => addWatch(symbol.name), app.watched.includes(symbol.name));
    item.className = 'symbol-item'; item.title = `${symbol.name}  ${symbol.address}`;
    const name = document.createElement('span'); name.textContent = symbol.name;
    const size = document.createElement('small'); size.textContent = `${symbol.size} B`;
    item.append(name, size); list.append(item);
  }
  if (!filtered.length) {
    const empty = document.createElement('div'); empty.className = 'side-empty';
    empty.textContent = app.attached ? '没有匹配的变量' : '连接并加载 ELF 后显示符号'; list.append(empty);
  } else if (filtered.length > 200) {
    const more = document.createElement('div'); more.className = 'side-empty'; more.textContent = '仅显示前 200 项，请缩小搜索范围'; list.append(more);
  }
  const options = $('symbol-options'); options.replaceChildren();
  for (const symbol of filtered.slice(0, 200)) {
    const option = document.createElement('option'); option.value = symbol.name; options.append(option);
  }
}
async function addWatch(name) {
  if (!name || app.watched.includes(name)) return;
  await action(async () => {
    await rpc('watch.add', { name });
    app.watched.push(name); $('watch-name').value = '';
    localStorage.setItem('sixer-watches', JSON.stringify(app.watched));
    renderWatch(); await refreshWatch();
  });
}
async function removeWatch(name) {
  await action(async () => {
    await rpc('watch.remove', { name });
    app.watched = app.watched.filter((item) => item !== name); app.values.delete(name);
    localStorage.setItem('sixer-watches', JSON.stringify(app.watched)); renderWatch();
  });
}
async function refreshWatch() {
  if (!app.attached || !app.watched.length) return;
  const data = await rpc('watch.refresh');
  for (const snapshot of data.variables) {
    const previous = app.values.get(snapshot.name);
    const currentKey = snapshot.value === undefined ? snapshot.hex : String(snapshot.value);
    const previousKey = previous && (previous.value === undefined ? previous.hex : String(previous.value));
    if (previous && currentKey !== previousKey) {
      app.changed.add(snapshot.name);
      clearTimeout(app.changedTimers.get(snapshot.name));
      app.changedTimers.set(snapshot.name, setTimeout(() => { app.changed.delete(snapshot.name); renderWatch(); }, 900));
    }
    app.values.set(snapshot.name, snapshot);
  }
  renderWatch();
  $('last-update').textContent = `最近采样 ${new Date().toLocaleTimeString()}`;
}
async function refreshStatus() {
  const status = await rpc('target.status');
  setState(status.state, status.pc);
  if (!app.attached) stopPolling();
}
async function loadSymbolsAndWatches() {
  const data = await rpc('debug.variables'); app.symbols = data.variables;
  app.watched = []; app.values.clear();
  const remembered = readSaved('sixer-watches', []);
  for (const name of Array.isArray(remembered) ? remembered : []) {
    if (!app.symbols.some((symbol) => symbol.name === name)) continue;
    try { await rpc('watch.add', { name }); app.watched.push(name); } catch { /* stale symbol */ }
  }
  renderWatch();
}
function stopPolling() { if (app.poll) clearInterval(app.poll); app.poll = null; }
function startPolling() {
  stopPolling();
  app.poll = setInterval(async () => {
    if (app.busy) return;
    app.busy = true;
    try { await refreshStatus(); if (app.attached && app.watched.length) await refreshWatch(); }
    catch (error) { handleError(error); }
    finally { app.busy = false; setState(app.state, $('pc-label').textContent.replace('PC ', '')); }
  }, Number($('refresh-interval').value));
}
async function connect() {
  const probeConfig = probePresets[$('probe-preset').value];
  const targetConfig = targetPresets[$('target-preset').value];
  const customConfigs = $('configs').value.split(/\r?\n/).map((v) => v.trim()).filter(Boolean);
  const params = { openocd: $('openocd').value.trim(), elf: $('elf').value.trim(), configs: [probeConfig, targetConfig, ...customConfigs], telnetPort: Number($('telnet-port').value), gdbPort: Number($('gdb-port').value) };
  if (!params.openocd || !params.elf) { notice('请填写 OpenOCD 和 ELF 路径', true); return; }
  if (!probeConfig || !targetConfig) { notice('请选择调试器探针和芯片型号', true); return; }
  remember();
  await action(async () => {
    await rpc('target.attach', params);
    setState('running');
    await identifyTarget();
    await loadSymbolsAndWatches(); await refreshStatus();
    $('connection').hidden = true; $('config-toggle').setAttribute('aria-expanded', 'false');
    notice(`已连接，找到 ${app.symbols.length} 个 ELF 全局变量`);
    startPolling();
  });
}
async function disconnect() {
  stopPolling();
  await action(async () => {
    await rpc('target.detach'); app.symbols = []; app.watched = []; app.values.clear(); app.changed.clear();
    $('register-rows').replaceChildren(); $('breakpoint-rows').replaceChildren();
    $('register-empty').hidden = false; $('breakpoint-empty').hidden = false;
    $('memory-result').textContent = '尚未读取内存';
    clearIdentification(); setState('detached'); renderWatch(); $('last-update').textContent = '尚无采样';
    notice('已断开目标');
  });
}
async function control(method) {
  await action(async () => { await rpc(method); await refreshStatus(); if (app.state === 'halted') await refreshVisible(); });
}
async function refreshRegisters() {
  const data = await rpc('reg.read'); $('architecture').textContent = data.architecture || '目标核心寄存器';
  const rows = $('register-rows'); rows.replaceChildren();
  for (const reg of data.registers) {
    const row = document.createElement('tr'); row.append(cell(reg.name, 'mono'), cell(reg.width), cell(reg.value, 'mono'));
    const actions = cell('', 'actions'); actions.append(button('修改', async () => {
      const value = prompt(`${reg.name} 新值（十进制或 0x 十六进制）`, reg.value);
      if (value === null) return;
      await action(async () => { await rpc('reg.write', { name: reg.name, value: value.trim() }); await refreshRegisters(); });
    })); row.append(actions); rows.append(row);
  }
  $('register-empty').hidden = data.registers.length > 0;
}
async function readMemory() {
  const address = $('memory-address').value.trim(); const length = Number($('memory-length').value);
  if (!address || !Number.isInteger(length) || length < 1 || length > 256) throw new Error('长度必须为 1-256 字节');
  const data = await rpc('mem.read', { address, length });
  const bytes = data.hex.match(/.{1,2}/g) || [];
  const base = BigInt(data.address);
  const lines = [];
  for (let i = 0; i < bytes.length; i += 16) {
    const group = bytes.slice(i, i + 16);
    const ascii = group.map((byte) => { const code = parseInt(byte, 16); return code >= 32 && code <= 126 ? String.fromCharCode(code) : '.'; }).join('');
    lines.push(`${'0x' + (base + BigInt(i)).toString(16).padStart(8, '0')}  ${group.join(' ').padEnd(47)}  ${ascii}`);
  }
  $('memory-result').textContent = lines.join('\n') || '没有返回数据';
}
async function refreshBreakpoints() {
  const data = await rpc('bp.list'); const rows = $('breakpoint-rows'); rows.replaceChildren();
  const names = { software: '软件断点', hardware: '硬件断点', read: '读监视点', write: '写监视点' };
  for (const bp of data.breakpoints) {
    const row = document.createElement('tr'); row.append(cell(bp.address, 'mono'), cell(names[bp.kind] || bp.kind), cell(bp.enabled ? '启用' : '停用'));
    const actions = cell('', 'actions');
    actions.append(button(bp.enabled ? '停用' : '启用', () => action(async () => { await rpc('bp.enable', { id: bp.id, enabled: !bp.enabled }); await refreshBreakpoints(); })));
    actions.append(button('删除', () => action(async () => { await rpc('bp.remove', { id: bp.id }); await refreshBreakpoints(); })));
    row.append(actions); rows.append(row);
  }
  $('breakpoint-empty').hidden = data.breakpoints.length > 0;
}
async function refreshVisible() {
  if (!app.attached) return;
  if (app.activeTab === 'watch') await refreshWatch();
  else if (app.activeTab === 'registers' && app.state === 'halted') await refreshRegisters();
  else if (app.activeTab === 'breakpoints') await refreshBreakpoints();
}
function selectTab(name) {
  app.activeTab = name;
  for (const tab of document.querySelectorAll('.tab')) {
    const selected = tab.dataset.tab === name;
    tab.classList.toggle('active', selected); tab.setAttribute('aria-selected', String(selected)); tab.tabIndex = selected ? 0 : -1;
    $(`panel-${tab.dataset.tab}`).hidden = !selected;
  }
  action(refreshVisible);
}

$('connect-form').addEventListener('submit', (event) => { event.preventDefault(); connect(); });
$('openocd-browse').addEventListener('click', () => browsePath('openocd', 'openocd'));
$('elf-browse').addEventListener('click', () => browsePath('elf', 'elf'));
$('identify-button').addEventListener('click', () => action(identifyTarget));
$('disconnect-button').addEventListener('click', disconnect);
for (const [id, method] of [['run-button', 'target.run'], ['halt-button', 'target.halt'], ['step-button', 'target.step']]) $(id).addEventListener('click', () => control(method));
$('watch-form').addEventListener('submit', (event) => { event.preventDefault(); addWatch($('watch-name').value.trim()); });
$('symbol-search').addEventListener('input', renderSymbols);
$('refresh-button').addEventListener('click', () => action(refreshWatch));
$('refresh-interval').addEventListener('change', () => { localStorage.setItem('sixer-refresh-interval', $('refresh-interval').value); startPolling(); });
$('register-refresh').addEventListener('click', () => action(refreshRegisters));
$('memory-form').addEventListener('submit', (event) => { event.preventDefault(); action(readMemory); });
$('breakpoint-refresh').addEventListener('click', () => action(refreshBreakpoints));
$('breakpoint-form').addEventListener('submit', (event) => { event.preventDefault(); action(async () => { await rpc('bp.add', { address: $('breakpoint-address').value.trim(), kind: $('breakpoint-kind').value }); $('breakpoint-address').value = ''; await refreshBreakpoints(); }); });
$('config-toggle').addEventListener('click', () => { $('connection').hidden = !$('connection').hidden; $('config-toggle').setAttribute('aria-expanded', String(!$('connection').hidden)); });
$('theme-toggle').addEventListener('click', () => { const theme = document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark'; document.documentElement.dataset.theme = theme; localStorage.setItem('sixer-theme', theme); });
for (const tab of document.querySelectorAll('.tab')) {
  tab.addEventListener('click', () => selectTab(tab.dataset.tab));
  tab.addEventListener('keydown', (event) => {
    if (!['ArrowLeft', 'ArrowRight', 'Home', 'End'].includes(event.key)) return;
    const tabs = [...document.querySelectorAll('.tab')];
    const index = tabs.indexOf(tab);
    const next = event.key === 'Home' ? 0 : event.key === 'End' ? tabs.length - 1 : (index + (event.key === 'ArrowRight' ? 1 : -1) + tabs.length) % tabs.length;
    event.preventDefault(); tabs[next].focus(); selectTab(tabs[next].dataset.tab);
  });
}
setState('detached'); renderWatch();
action(async () => {
  await refreshStatus();
  if (app.attached) {
    await identifyTarget();
    await loadSymbolsAndWatches();
    $('connection').hidden = true; $('config-toggle').setAttribute('aria-expanded', 'false');
    startPolling();
  }
});
