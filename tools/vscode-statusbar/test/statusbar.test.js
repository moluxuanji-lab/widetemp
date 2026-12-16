'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const e = require('../extension');

const root = path.resolve('test-fixture-Widetemp');
const app = 'lince_FireExitingGuisherController';
const desktop = 'widetemp-desktop/main.cpp';
const boot = app + '-bootloader/main.c';
const firmware = app + '/main.c';
const build = 'widetempLocal.buildActive';
const menu = 'widetempLocal.buildOptions';
const variable = '$' + '{workspaceFolder}';
const localUri = fsPath => ({ fsPath, scheme: 'file' });
const listener = () => ({ dispose() {} });

function harness() {
  const folder = { uri: localUri(root) };
  const handlers = {}, items = {}, called = [], notices = [];
  const saved = new Map();
  class ProcessExecution {
    constructor(process, args, options) { Object.assign(this, { process, args, options }); }
  }
  let entries = [], nextPick, nextConfirm;
  const task = (name, action = e.labels.get(name), extra = {}) => ({
    name, source: 'Workspace', scope: folder,
    execution: new ProcessExecution('py', ['-3', variable + '/tools/dev.py', action], { cwd: variable }),
    ...extra,
  });
  function editor(rel, scheme = 'file') {
    vscode.window.activeTextEditor = rel === undefined ? undefined : {
      document: { uri: { scheme, fsPath: path.resolve(root, rel) } },
    };
  }
  const vscode = {
    ProcessExecution,
    StatusBarAlignment: { Left: 1 },
    workspace: {
      workspaceFolders: [folder], isTrusted: true,
      getWorkspaceFolder(uri) { return path.relative(root, uri.fsPath).startsWith('..') ? undefined : folder; },
      onDidChangeWorkspaceFolders: listener, onDidGrantWorkspaceTrust: listener,
    },
    window: {
      createStatusBarItem(id) {
        const item = { show() { this.visible = true; }, hide() { this.visible = false; }, dispose() {} };
        items[id] = item;
        return item;
      },
      showQuickPick(items) { return nextPick?.(items); },
      showWarningMessage() { notices.push('warning'); return nextConfirm?.(); },
      showErrorMessage() { notices.push('error'); },
      onDidChangeActiveTextEditor: listener,
    },
    commands: {
      executeCommand() {},
      registerCommand(name, callback) { handlers[name] = callback; return listener(); },
    },
    tasks: {
      taskExecutions: [], fetchTasks() { return Promise.resolve(entries); },
      onDidStartTask: listener, onDidEndTask: listener,
      executeTask(entry) { called.push(entry); },
    },
  };
  const context = {
    subscriptions: [],
    workspaceState: { get: k => saved.get(k), update(k,v) { saved.set(k,v); } },
  };
  const files = { realpath: async s => s, stat: async () => ({ isFile: () => true }) };
  const controller = e.activateWith(vscode, context, files);
  const click = command => handlers[command]();
  function pick(value) {
    nextPick = items => {
      const item = items.find(x => x.label === value);
      assert.ok(item && item.label === value);
      return item;
    };
  }
  return {
    vscode, folder, files, saved, controller, click, items, task, editor, notices, called, pick,
    setEntries: next => { entries = next; },
    setPicker: fn => { nextPick = fn; },
    confirm: (answer) => { nextConfirm = () => answer; },
  };
}

test('canonical source ownership is explicit, case separators use the host path dialect', () => {
  const w = path.win32;
  assert.equal(e.activeTarget('C:\\repo', 'C:\\repo\\widetemp-desktop\\main.cpp', w).name, 'Desktop');
  assert.equal(e.activeTarget('C:\\repo', 'C:\\repo\\' + app + '-bootloader\\main.c', w).name, 'Bootloader');
  for (const file of ['C:\\repo\\README.md', 'C:\\other\\widetemp-desktop\\main.cpp', 'D:\\repo\\widetemp-desktop\\main.cpp', 'C:\\repo\\__proto__\\test']) {
    assert.equal(e.activeTarget('C:\\repo', file, w), undefined);
  }
});

test('click immediately builds correct target; labels match all 15 actions', async () => {
  const h = harness();
  assert.equal(e.labels.size, 15);
  for (const [active, label] of [[desktop, 'Desktop (Qt): Build'], [firmware, 'Firmware (GCC): Build'], [boot, 'Bootloader (GCC): Build']]) {
    h.editor(active);
    h.setEntries([h.task(label)]);
    await h.controller.refresh();
    assert.match(h.items['widetempLocal.activeBuild'].text, /Build /);
    await h.click(build);
    assert.equal(h.called.at(-1).name, label);
  }
  assert.equal(h.called.length, 3);
});

test('GCC/Keil selection in workspace state is independent and starts nothing', async () => {
  const h = harness();
  h.editor(firmware);
  h.pick('Use Keil');
  await h.click(menu);
  assert.equal(h.called.length, 0);
  assert.equal(h.saved.get('toolchain.Firmware'), 'Keil');
  assert.equal(h.saved.get('toolchain.Bootloader'), undefined);
  h.setEntries([h.task('Firmware (Keil): Rebuild')]);
  h.pick('Rebuild');
  await h.click(menu);
  assert.equal(h.called[0].name, 'Firmware (Keil): Rebuild');
});

test('Clean receives explicit confirmation before fetch or execution', async () => {
  const h = harness();
  h.editor(boot);
  h.setEntries([h.task('Bootloader (GCC): Clean')]);
  h.pick('Clean');
  h.confirm(undefined);
  let fetches = 0;
  const fetch = h.vscode.tasks.fetchTasks;
  h.vscode.tasks.fetchTasks = async () => { fetches++; return fetch(); };
  await h.click(menu);
  assert.equal(fetches, 0);
  assert.equal(h.called.length, 0);
  h.confirm('Clean');
  await h.click(menu);
  assert.equal(h.called[0].name, 'Bootloader (GCC): Clean');
});

test('rejects duplicate labels, foreign workspace/task provider, shell and changed process arguments', async () => {
  const h = harness();
  h.editor(desktop);
  const label = 'Desktop (Qt): Build';
  const valid = h.task(label);
  for (const candidates of [
    [valid, valid],
    [h.task(label, 'boot')],
    [h.task(label, 'desktop', { source: 'Another Extension' })],
    [h.task(label, 'desktop', { scope: { uri: localUri(path.resolve(root, '..', 'wrong')) } })],
    [h.task(label, 'desktop', { execution: { process: 'py', args: ['-3', variable + '/tools/dev.py', 'desktop'] } })],
    [h.task(label, 'desktop', { execution: new h.vscode.ProcessExecution('py', ['-3', './other.py', 'desktop'], { cwd: variable }) })],
    [h.task(label, 'desktop', { execution: new h.vscode.ProcessExecution('py', ['-3', variable + '/tools/dev.py', 'desktop'], { cwd: variable, env: { PATH: 'fake' } }) })],
  ]) {
    h.setEntries(candidates);
    await h.click(build);
    assert.equal(h.called.length, 0);
  }
  assert.equal(h.notices.length, 7);
});

test('invalid/restricted states, missing project markers, and physical path aliases hide controls', async () => {
  const h = harness();
  const item = h.items['widetempLocal.activeBuild'];
  for (const [file, scheme] of [[undefined], ['README.md'], ['../other/widetemp-desktop/main.cpp'], [desktop, 'untitled']]) {
    h.editor(file, scheme);
    await h.controller.refresh();
    await h.click(build);
    assert.equal(item.visible, false);
  }
  h.editor(desktop);
  h.vscode.workspace.isTrusted = false;
  await h.controller.refresh();
  await h.click(build);
  assert.equal(item.visible, false);
  h.vscode.workspace.isTrusted = true;
  h.vscode.workspace.workspaceFolders.push({uri: localUri(path.resolve('/prefix/other'))});
  await h.controller.refresh();
  assert.equal(item.visible, false);
  h.vscode.workspace.workspaceFolders.pop();
  h.files.realpath = async s => s.endsWith('main.cpp') ? path.resolve(root, boot) : s;
  await h.controller.refresh();
  assert.equal(item.visible, false);
  h.files.realpath = async s => s;
  h.files.stat = async () => ({ isFile: () => false });
  await h.controller.refresh();
  assert.equal(item.visible, false);
  assert.deepEqual(h.called, []);
});

test('double clicks, active tasks, and target switches while waiting do not dispatch a second/wrong task', async () => {
  const h = harness();
  h.editor(desktop);
  const task = h.task('Desktop (Qt): Build');
  h.setEntries([task]);
  let entered, release;
  const enteredWait = new Promise(r => { entered = r; });
  const blocked = new Promise(r => { release = r; });
  h.vscode.tasks.fetchTasks = async () => { entered(); await blocked; return [task]; };
  const first = h.click(build);
  await enteredWait;
  await h.click(build);
  release();
  await first;
  assert.equal(h.called.length, 1);
  h.vscode.tasks.taskExecutions = [{ task: h.task('Bootloader (Keil): Clean') }];
  await h.click(build);
  assert.equal(h.called.length, 1);
  h.vscode.tasks.taskExecutions = [];
  h.vscode.tasks.fetchTasks = async () => { h.editor(firmware); return [task]; };
  await h.click(build);
  assert.equal(h.called.length, 1);
});

test('changing target while the action picker is open cancels the selection', async () => {
  const h = harness();
  h.editor(firmware);
  h.setPicker(items => {
    h.editor(boot);
    return items.find(x => x.label === 'Use Keil');
  });
  await h.click(menu);
  assert.equal(h.saved.size, 0);
  assert.equal(h.called.length, 0);
});

test('missing files are quiet but unexpected lookup and menu failures are reported', async t => {
  const warn = t.mock.method(console, 'warn', () => {});
  const h = harness();
  h.editor(firmware);
  const realpath = h.files.realpath;
  h.files.realpath = async () => { throw Object.assign(new Error('missing'), { code: 'ENOENT' }); };
  await h.controller.refresh();
  assert.equal(warn.mock.callCount(), 0);
  h.files.realpath = async () => { throw new TypeError('lookup'); };
  await h.controller.refresh();
  assert.equal(warn.mock.callCount(), 1);
  h.files.realpath = realpath;
  h.setPicker(async () => { throw new Error('menu'); });
  await h.click(menu);
  assert.deepEqual(h.notices, ['error']);
  h.pick('Use Keil');
  await h.click(menu);
  assert.equal(h.saved.get('toolchain.Firmware'), 'Keil');
  h.vscode.commands.executeCommand = async () => { throw new Error('context'); };
  await h.controller.refresh();
  await new Promise(resolve => setImmediate(resolve));
  assert.ok(warn.mock.calls.some(call => call.arguments[0].includes('context update')));
});
