const { contextBridge, ipcRenderer } = require("electron");

// The only desktop powers the web page gets: turn the camera on/off and hand it frames.
contextBridge.exposeInMainWorld("topLiveCam", {
  start: () => ipcRenderer.invoke("vcam:start"),
  stop: () => ipcRenderer.invoke("vcam:stop"),
  frame: (nv12) => ipcRenderer.send("vcam:frame", nv12),
});
