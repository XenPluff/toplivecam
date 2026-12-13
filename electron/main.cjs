const { app, BrowserWindow, ipcMain, shell } = require("electron");
const { spawn } = require("node:child_process");
const net = require("node:net");
const path = require("node:path");

const SITE = "https://vidu-prompt-playground.lovable.app";
const PIPE = "\\\\.\\pipe\\TopLiveCam.Frame.v1";
const W = 1280, H = 720, BYTES = (W * H * 3) / 2;
const NATIVE = path.join(__dirname, "native");

let host = null;
let pipe = null;
let seq = 0;

function startCamera() {
  if (process.platform !== "win32") return Promise.resolve({ ok: false, error: "Windows only" });
  if (host) return Promise.resolve({ ok: true });
  return new Promise((resolve) => {
    host = spawn(path.join(NATIVE, "TopLiveCam.Camera.Host.exe"), [], { windowsHide: true });
    let done = false;
    host.stdout.on("data", (d) => {
      const text = String(d);
      if (!done && text.includes('"ready"')) { done = true; resolve({ ok: true }); }
      if (!done && text.includes('"error"')) { done = true; resolve({ ok: false, error: "Windows refused to add the camera" }); }
    });
    host.on("error", () => { host = null; if (!done) { done = true; resolve({ ok: false, error: "Camera helper missing" }); } });
    host.on("exit", () => { host = null; closePipe(); if (!done) { done = true; resolve({ ok: false, error: "Camera helper stopped" }); } });
  });
}

function closePipe() { pipe?.destroy(); pipe = null; }

function stopCamera() {
  closePipe();
  if (host) { host.stdin.write("stop\n"); host = null; }
  return { ok: true };
}

function sendFrame(data) {
  if (!host || !(data instanceof Uint8Array) || data.length !== BYTES) return;
  if (!pipe) {
    // The pipe only exists while an app (Zoom, Telegram…) has the camera open.
    pipe = net.connect(PIPE);
    pipe.on("error", closePipe);
    pipe.on("close", () => { pipe = null; });
    return;
  }
  if (pipe.writableLength > BYTES) return; // drop frames rather than build lag
  const header = Buffer.alloc(24);
  header.writeUInt32LE(0x31434c54, 0); header.writeUInt32LE(1, 4);
  header.writeUInt32LE(W, 8); header.writeUInt32LE(H, 12);
  header.writeUInt32LE(BYTES, 16); header.writeUInt32LE(seq++ >>> 0, 20);
  pipe.write(header); pipe.write(Buffer.from(data.buffer, data.byteOffset, data.length));
}

const fromSite = (e) => { try { return new URL(e.senderFrame.url).origin === SITE; } catch { return false; } };
ipcMain.handle("vcam:start", (e) => (fromSite(e) ? startCamera() : { ok: false }));
ipcMain.handle("vcam:stop", () => stopCamera());
ipcMain.on("vcam:frame", (e, data) => { if (fromSite(e)) sendFrame(data); });

function createWindow() {
  const win = new BrowserWindow({
    width: 1280, height: 860,
    webPreferences: { contextIsolation: true, nodeIntegration: false, preload: path.join(__dirname, "preload.cjs") },
  });
  win.loadURL(SITE);
}

app.on("web-contents-created", (_e, contents) => {
  contents.setWindowOpenHandler(({ url }) => {
    if (/^https?:/.test(url)) shell.openExternal(url);
    return { action: "deny" };
  });
});
if (!app.requestSingleInstanceLock()) app.exit(0);
app.on("second-instance", () => BrowserWindow.getAllWindows()[0]?.focus());
app.on("before-quit", stopCamera);
app.on("window-all-closed", () => app.quit());
app.whenReady().then(createWindow);
