import { resolve } from 'path'
import { defineConfig, externalizeDepsPlugin } from 'electron-vite'
import react from '@vitejs/plugin-react'

export default defineConfig({
  main: { plugins: [externalizeDepsPlugin()] },
  preload: { plugins: [externalizeDepsPlugin()] },
  renderer: {
    resolve: { alias: { '@': resolve('src/renderer/src') } },
    // electron-vite leaves the renderer unminified by default; the markdown
    // stack (unified/remark/micromark) makes that worth turning on.
    build: { minify: true },
    plugins: [react()]
  }
})
