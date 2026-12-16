'use strict';

const path = require('node:path');
const fs = require('node:fs/promises');

const commands = { build: 'widetempLocal.buildActive', menu: 'widetempLocal.buildOptions' };
const targetKey = 'widetempLocal.targetActive';
const app = 'lince_FireExitingGuisherController';
const targets = {
  'widetemp-desktop': { name: 'Desktop', toolchains: ['Qt'] },
  [app]: { name: 'Firmware', toolchains: ['GCC', 'Keil'] },
  [app + '-bootloader']: { name: 'Bootloader', toolchains: ['GCC', 'Keil'] },
};
const actions = ['Build', 'Rebuild', 'Clean'];
const argumentsByPrefix = {
  'Desktop (Qt)': ['desktop', 'desktop-rebuild', 'desktop-clean'],
  'Firmware (GCC)': ['app', 'app-rebuild', 'app-clean'],
  'Firmware (Keil)': ['app-keil-build', 'app-keil', 'app-keil-clean'],
  'Bootloader (GCC)': ['boot', 'boot-rebuild', 'boot-clean'],
  'Bootloader (Keil)': ['boot-keil-build', 'boot-keil', 'boot-keil-clean'],
};
const markers = [
  ['widetemp-desktop', 'CMakeLists.txt'],
  [app, 'project.uvprojx'],
  [app + '-bootloader', 'project.uvprojx'],
  ['tools', 'dev.py'],
  ['.vscode', 'tasks.json'],
];
const labels = new Map();
for (const [prefix, args] of Object.entries(argumentsByPrefix)) {
  actions.forEach((action, i) => labels.set(prefix + ': ' + action, args[i]));
}

function activeTarget(root, activePath, paths = path) {
  const rel = paths.relative(root, activePath);
  if (!rel || paths.isAbsolute(rel)) return undefined;
  const parts = rel.split(paths.sep);
  if (parts.length < 2 || parts[0] === '..') return undefined;
  const folder = parts[0];
  return Object.hasOwn(targets, folder) ? { folder, ...targets[folder] } : undefined;
}

function sameFsPath(a, b) {
  return typeof a === 'string' && typeof b === 'string' &&
    path.isAbsolute(a) && path.isAbsolute(b) && path.relative(a, b) === '';
}

function taskForFolder(task, folder) {
  return task.scope && typeof task.scope === 'object' &&
    task.scope.uri && task.scope.uri.scheme === 'file' &&
    sameFsPath(task.scope.uri.fsPath, folder.uri.fsPath);
}

function matchesEntry(vscode, task, folder, label) {
  if (!labels.has(label) || task.name !== label || task.source !== 'Workspace' ||
      !taskForFolder(task, folder) || task.isBackground) return false;
  const exe = task.execution;
  if (!(exe instanceof vscode.ProcessExecution) || !/^(py|py\.exe)$/i.test(exe.process)) return false;
  const root = folder.uri.fsPath;
  const devScript = path.join(root, 'tools', 'dev.py');
  const expectedVariable = '$' + '{workspaceFolder}';
  const args = exe.args;
  if (!Array.isArray(args) || args.length !== 3 || args[0] !== '-3' ||
      args[2] !== labels.get(label)) return false;
  const script = args[1];
  if (script !== expectedVariable + '/tools/dev.py' && !sameFsPath(script, devScript)) return false;
  const options = exe.options;
  if (!options || (options.cwd !== expectedVariable && !sameFsPath(options.cwd, root))) return false;
  return !options.env || Object.keys(options.env).length === 0;
}

function activateWith(vscode, context, fileSystem = fs) {
  const build = vscode.window.createStatusBarItem(
    'widetempLocal.activeBuild', vscode.StatusBarAlignment.Left, 180
  );
  const menu = vscode.window.createStatusBarItem(
    'widetempLocal.buildOptions', vscode.StatusBarAlignment.Left, 179
  );
  build.name = 'Widetemp: Build Active Target';
  menu.name = 'Widetemp: Build Options';
  menu.text = '$(ellipsis)';
  menu.command = commands.menu;
  menu.accessibilityInformation = { label: 'Widetemp build options', role: 'button' };
  let busy = false;
  let menuOpen = false;
  let generation = 0;

  function toolchain(target) {
    const saved = context.workspaceState.get('toolchain.' + target.name);
    return target.toolchains.includes(saved) ? saved : target.toolchains[0];
  }

  async function getTarget() {
    const folders = vscode.workspace.workspaceFolders;
    const uri = vscode.window.activeTextEditor?.document.uri;
    if (!vscode.workspace.isTrusted || folders?.length !== 1 || uri?.scheme !== 'file') return;
    const folder = vscode.workspace.getWorkspaceFolder(uri);
    if (!folder || folder.uri.scheme !== 'file' || !taskForFolder({ scope: folders[0] }, folder)) return;
    const lexical = activeTarget(folder.uri.fsPath, uri.fsPath);
    if (!lexical) return;
    try {
      const realRoot = await fileSystem.realpath(folder.uri.fsPath);
      const [realFile, ...stats] = await Promise.all([
        fileSystem.realpath(uri.fsPath),
        ...markers.map(async components => {
          const marker = path.join(realRoot, ...components);
          const actual = await fileSystem.realpath(marker);
          return sameFsPath(marker, actual) && (await fileSystem.stat(actual)).isFile();
        }),
      ]);
      if (stats.some(ok => !ok)) return;
      const target = activeTarget(realRoot, realFile);
      return target?.folder === lexical.folder ? { ...target, workspace: folder } : undefined;
    } catch (error) {
      if (error?.code !== 'ENOENT') console.warn('Widetemp target lookup failed', error);
      return undefined;
    }
  }

  function sameTarget(a, b) {
    return a && b && a.folder === b.folder && taskForFolder({ scope: a.workspace }, b.workspace);
  }

  function inProgress(workspace) {
    return vscode.tasks.taskExecutions.some(
      ({ task }) => taskForFolder(task, workspace) && labels.has(task.name)
    );
  }

  function paint(target) {
    void Promise.resolve(vscode.commands.executeCommand('setContext', targetKey, Boolean(target))).catch(error => console.warn('Widetemp context update failed', error));
    if (!target) {
      build.hide();
      menu.hide();
      return;
    }
    const prefix = target.name + ' (' + toolchain(target) + ')';
    const running = busy || inProgress(target.workspace);
    build.text = running ? '$(sync~spin) ' + prefix : '$(tools) Build ' + prefix;
    build.command = running ? undefined : commands.build;
    build.tooltip = running ? 'A Widetemp build operation is already running.' : 'Build ' + prefix;
    build.accessibilityInformation = { label: build.tooltip, role: 'button' };
    menu.tooltip = 'Rebuild, Clean or choose the toolchain for ' + target.name;
    build.show();
    menu.show();
  }

  async function refresh() {
    const id = ++generation;
    const target = await getTarget();
    if (id === generation) paint(target);
  }

  async function run(action, target, selected) {
    if (!actions.includes(action) || busy) return;
    busy = true;
    let working = target;
    try {
      working = await getTarget();
      if (!working || (target && !sameTarget(working, target))) return;
      const chosen = selected || toolchain(working);
      if (!working.toolchains.includes(chosen)) return;
      const prefix = working.name + ' (' + chosen + ')';
      const label = prefix + ': ' + action;
      void refresh();
      if (inProgress(working.workspace)) return;
      if (action === 'Clean') {
        const clicked = await vscode.window.showWarningMessage(
          'Clean generated output for ' + prefix + '?', { modal: true }, 'Clean'
        );
        if (clicked !== 'Clean') return;
      }
      const candidates = (await vscode.tasks.fetchTasks()).filter(
        t => matchesEntry(vscode, t, working.workspace, label)
      );
      if (!sameTarget(working, await getTarget()) || inProgress(working.workspace)) return;
      if (candidates.length !== 1) {
        void vscode.window.showWarningMessage(
          'Could not uniquely match the checked-in task "' + label + '". Nothing was run.'
        );
        return;
      }
      await vscode.tasks.executeTask(candidates[0]);
    } catch {
      void vscode.window.showErrorMessage('Could not start the Widetemp task. Open the Tasks output for details.');
    } finally {
      busy = false;
      void refresh();
    }
  }

  async function openOptions() {
    if (menuOpen) return;
    menuOpen = true;
    try {
      const target = await getTarget();
      if (!target || busy || inProgress(target.workspace)) return;
      const selected = toolchain(target);
      const items = [
        { label: 'Rebuild', action: 'Rebuild' },
        { label: 'Clean', action: 'Clean' },
        ...target.toolchains.filter(t => t !== selected).map(t => ({
          label: 'Use ' + t, replacement: t,
        })),
      ];
      const choice = await vscode.window.showQuickPick(items, {
        title: target.name + ' (' + selected + ')',
        placeHolder: 'Choose a build action or toolchain',
      });
      if (!choice || !sameTarget(target, await getTarget())) return;
      if (choice.replacement && target.toolchains.includes(choice.replacement)) {
        await context.workspaceState.update('toolchain.' + target.name, choice.replacement);
        void refresh();
      } else if (choice.action) {
        await run(choice.action, target, selected);
      }
    } catch (error) {
      console.warn('Widetemp build options failed', error);
      void vscode.window.showErrorMessage('Could not apply Widetemp build options. See the extension host log.');
    } finally {
      menuOpen = false;
    }
  }

  const refreshSoon = () => { void refresh(); };
  context.subscriptions.push(
    build, menu,
    vscode.commands.registerCommand(commands.build, () => run('Build')),
    vscode.commands.registerCommand(commands.menu, openOptions),
    vscode.window.onDidChangeActiveTextEditor(refreshSoon),
    vscode.workspace.onDidChangeWorkspaceFolders(refreshSoon),
    vscode.workspace.onDidGrantWorkspaceTrust(refreshSoon),
    vscode.tasks.onDidStartTask(refreshSoon),
    vscode.tasks.onDidEndTask(refreshSoon)
  );
  void refresh();
  return { refresh };
}

function activate(context) {
  activateWith(require('vscode'), context);
}

module.exports = { activate, activateWith, activeTarget, labels, matchesEntry };
