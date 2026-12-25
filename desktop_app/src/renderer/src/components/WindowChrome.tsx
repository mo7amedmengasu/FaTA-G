import { useEffect, useState } from 'react'

const Icon = {
  minimize: (
    <svg width="10" height="10" viewBox="0 0 10 10">
      <rect x="0" y="4.5" width="10" height="1" fill="currentColor" />
    </svg>
  ),
  maximize: (
    <svg width="10" height="10" viewBox="0 0 10 10">
      <rect x="0.5" y="0.5" width="9" height="9" fill="none" stroke="currentColor" />
    </svg>
  ),
  restore: (
    <svg width="10" height="10" viewBox="0 0 10 10">
      <rect x="0.5" y="2.5" width="7" height="7" fill="none" stroke="currentColor" />
      <path d="M2.5 2.5V0.5h7v7h-2" fill="none" stroke="currentColor" />
    </svg>
  ),
  close: (
    <svg width="10" height="10" viewBox="0 0 10 10">
      <path d="M0 0l10 10M10 0L0 10" stroke="currentColor" strokeWidth="1.1" />
    </svg>
  ),
  plus: (
    <svg width="9" height="9" viewBox="0 0 9 9">
      <path d="M4.5 0v9M0 4.5h9" stroke="currentColor" strokeWidth="1.1" />
    </svg>
  ),
  minus: (
    <svg width="9" height="9" viewBox="0 0 9 9">
      <path d="M0 4.5h9" stroke="currentColor" strokeWidth="1.1" />
    </svg>
  )
}

/**
 * Window controls and zoom. The window is frameless so that the title bar can
 * match the rest of the interface, which means minimise, maximise, close and
 * the drag region all have to be provided here.
 */
export default function WindowChrome(): React.JSX.Element {
  const [maximized, setMaximized] = useState(false)
  const [zoom, setZoom] = useState(1)

  useEffect(() => {
    void window.fatag.isMaximized().then(setMaximized)
    return window.fatag.onWindowState((state) => setMaximized(state.maximized))
  }, [])

  const changeZoom = async (direction: 'in' | 'out' | 'reset'): Promise<void> => {
    setZoom(await window.fatag.zoom(direction))
  }

  // Ctrl +, Ctrl - and Ctrl 0, matching what people expect from a desktop app.
  useEffect(() => {
    const onKey = (e: KeyboardEvent): void => {
      if (!e.ctrlKey && !e.metaKey) return
      if (e.key === '=' || e.key === '+') { e.preventDefault(); void changeZoom('in') }
      else if (e.key === '-') { e.preventDefault(); void changeZoom('out') }
      else if (e.key === '0') { e.preventDefault(); void changeZoom('reset') }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [])

  return (
    <>
      <div className="zoom-group" title="Zoom (Ctrl + / Ctrl - / Ctrl 0)">
        <button className="win-btn" onClick={() => void changeZoom('out')} aria-label="Zoom out">
          {Icon.minus}
        </button>
        <span
          className="zoom-level"
          onClick={() => void changeZoom('reset')}
          title="Reset zoom"
        >
          {Math.round(zoom * 100)}%
        </span>
        <button className="win-btn" onClick={() => void changeZoom('in')} aria-label="Zoom in">
          {Icon.plus}
        </button>
      </div>

      <div className="titlebar-sep" />

      <div className="win-controls">
        <button
          className="win-btn"
          onClick={() => void window.fatag.minimize()}
          aria-label="Minimise"
          title="Minimise"
        >
          {Icon.minimize}
        </button>
        <button
          className="win-btn"
          onClick={() => void window.fatag.toggleMaximize().then(setMaximized)}
          aria-label={maximized ? 'Restore' : 'Maximise'}
          title={maximized ? 'Restore' : 'Maximise'}
        >
          {maximized ? Icon.restore : Icon.maximize}
        </button>
        <button
          className="win-btn danger"
          onClick={() => void window.fatag.close()}
          aria-label="Close"
          title="Close"
        >
          {Icon.close}
        </button>
      </div>
    </>
  )
}
