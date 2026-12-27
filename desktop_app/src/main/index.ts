import { app, shell, BrowserWindow, ipcMain, dialog } from 'electron'
import { join } from 'path'
import { readFileSync, writeFileSync } from 'fs'
import { electronApp, optimizer, is } from '@electron-toolkit/utils'
import { locateTool, runTool } from './engine'
import { registerAgentIpc } from './agent/host'
import type { RunConfig } from './types'

/** The agent streams events to whichever window is current. */
let mainWindow: BrowserWindow | null = null

function createWindow(): void {
  const window = new BrowserWindow({
    width: 1440,
    height: 940,
    minWidth: 1100,
    minHeight: 720,
    show: false,
    // The interface draws its own title bar, so the window controls, the drag
    // region and the zoom buttons all live in the renderer.
    frame: false,
    autoHideMenuBar: true,
    backgroundColor: '#0b1016',
    webPreferences: {
      preload: join(__dirname, '../preload/index.js'),
      sandbox: false,
      contextIsolation: true,
      nodeIntegration: false
    }
  })

  mainWindow = window
  window.on('closed', () => {
    if (mainWindow === window) mainWindow = null
  })
  window.on('ready-to-show', () => window.show())
  // Keep the renderer's maximise/restore icon in step with the real state,
  // including changes the window manager makes on its own.
  const reportState = (): void =>
    window.webContents.send('window:state', { maximized: window.isMaximized() })
  window.on('maximize', reportState)
  window.on('unmaximize', reportState)
  window.on('enter-full-screen', reportState)
  window.on('leave-full-screen', reportState)
  window.webContents.setWindowOpenHandler(({ url }) => {
    shell.openExternal(url)
    return { action: 'deny' }
  })

  if (is.dev && process.env['ELECTRON_RENDERER_URL']) {
    window.loadURL(process.env['ELECTRON_RENDERER_URL'])
  } else {
    window.loadFile(join(__dirname, '../renderer/index.html'))
  }
}

app.whenReady().then(() => {
  electronApp.setAppUserModelId('com.fatag.studio')
  app.on('browser-window-created', (_, window) => optimizer.watchWindowShortcuts(window))

  const caller = (event: Electron.IpcMainInvokeEvent): BrowserWindow | null =>
    BrowserWindow.fromWebContents(event.sender)

  ipcMain.handle('window:minimize', (e) => caller(e)?.minimize())
  ipcMain.handle('window:toggle-maximize', (e) => {
    const win = caller(e)
    if (!win) return false
    if (win.isMaximized()) win.unmaximize()
    else win.maximize()
    return win.isMaximized()
  })
  ipcMain.handle('window:close', (e) => caller(e)?.close())
  ipcMain.handle('window:is-maximized', (e) => caller(e)?.isMaximized() ?? false)

  // Zoom is clamped so the dense tables cannot be scaled into uselessness.
  ipcMain.handle('window:zoom', (e, direction: 'in' | 'out' | 'reset') => {
    const contents = caller(e)?.webContents
    if (!contents) return 1
    const current = contents.getZoomFactor()
    const next =
      direction === 'reset' ? 1 : Math.min(2, Math.max(0.6, current + (direction === 'in' ? 0.1 : -0.1)))
    contents.setZoomFactor(Number(next.toFixed(2)))
    return contents.getZoomFactor()
  })

  ipcMain.handle('tool:locate', (_e, override?: string) => locateTool(override))

  ipcMain.handle('tool:pick-binary', async () => {
    const result = await dialog.showOpenDialog({
      title: 'Select the fata-g executable',
      properties: ['openFile']
    })
    return result.canceled ? null : result.filePaths[0]
  })

  ipcMain.handle('file:open', async (_e, kind: 'bench' | 'vectors') => {
    const filters =
      kind === 'bench'
        ? [{ name: 'ISCAS BENCH netlist', extensions: ['bench'] }]
        : [{ name: 'Vector file', extensions: ['vec', 'txt'] }]
    const result = await dialog.showOpenDialog({
      title: kind === 'bench' ? 'Open a netlist' : 'Open a vector file',
      filters: [...filters, { name: 'All files', extensions: ['*'] }],
      properties: ['openFile']
    })
    if (result.canceled) return null
    const path = result.filePaths[0]
    return { path, preview: readFileSync(path, 'utf8').slice(0, 20000) }
  })

  ipcMain.handle('file:read', (_e, path: string) => {
    try {
      return readFileSync(path, 'utf8').slice(0, 20000)
    } catch {
      return null
    }
  })

  ipcMain.handle(
    'tool:run',
    (_e, payload: { binary: string; netlist: string; config: RunConfig; vectors?: string }) =>
      runTool(payload.binary, payload.netlist, payload.config, payload.vectors)
  )

  ipcMain.handle(
    'file:save',
    async (_e, payload: { contents: string; suggested: string }) => {
      const result = await dialog.showSaveDialog({
        title: 'Save',
        defaultPath: payload.suggested
      })
      if (result.canceled || !result.filePath) return null
      writeFileSync(result.filePath, payload.contents)
      return result.filePath
    }
  )

  const disposeAgent = registerAgentIpc(() => mainWindow)
  app.on('will-quit', () => void disposeAgent())

  createWindow()
  app.on('activate', () => {
    if (BrowserWindow.getAllWindows().length === 0) createWindow()
  })
})

app.on('window-all-closed', () => {
  if (process.platform !== 'darwin') app.quit()
})
