import { useCallback, useEffect, useRef } from 'react'

interface Props {
  /** Which panel the splitter resizes: the one on its left or on its right. */
  side: 'left' | 'right'
  width: number
  min: number
  max: number
  onChange: (width: number) => void
  onReset: () => void
}

/**
 * A drag handle between two panels. Pointer capture keeps the drag alive when
 * the cursor crosses an iframe or leaves the window, and the cursor and text
 * selection are pinned on <body> for the duration so the whole window behaves
 * as one drag rather than selecting text under the pointer.
 */
export default function Splitter(props: Props): React.JSX.Element {
  const { side, min, max, onChange } = props
  const dragging = useRef(false)

  const widthFor = useCallback(
    (clientX: number): number => {
      const raw = side === 'left' ? clientX : window.innerWidth - clientX
      return Math.round(Math.min(max, Math.max(min, raw)))
    },
    [side, min, max]
  )

  const onPointerDown = (event: React.PointerEvent<HTMLDivElement>): void => {
    event.preventDefault()
    dragging.current = true
    event.currentTarget.setPointerCapture(event.pointerId)
    document.body.classList.add('resizing')
  }

  const onPointerMove = (event: React.PointerEvent<HTMLDivElement>): void => {
    if (!dragging.current) return
    onChange(widthFor(event.clientX))
  }

  const stop = (event: React.PointerEvent<HTMLDivElement>): void => {
    if (!dragging.current) return
    dragging.current = false
    event.currentTarget.releasePointerCapture(event.pointerId)
    document.body.classList.remove('resizing')
  }

  // A panel can end up wider than the window after the window shrinks.
  useEffect(() => {
    const clamp = (): void => onChange(Math.min(props.width, max, window.innerWidth - 420))
    window.addEventListener('resize', clamp)
    return () => window.removeEventListener('resize', clamp)
  }, [onChange, props.width, max])

  return (
    <div
      className="splitter"
      role="separator"
      aria-orientation="vertical"
      aria-valuenow={props.width}
      aria-valuemin={min}
      aria-valuemax={max}
      title="Drag to resize · double-click to reset"
      onPointerDown={onPointerDown}
      onPointerMove={onPointerMove}
      onPointerUp={stop}
      onPointerCancel={stop}
      onDoubleClick={props.onReset}
      onKeyDown={(e) => {
        if (e.key === 'ArrowLeft') onChange(Math.max(min, props.width + (side === 'left' ? -16 : 16)))
        if (e.key === 'ArrowRight') onChange(Math.min(max, props.width + (side === 'left' ? 16 : -16)))
      }}
      tabIndex={0}
    />
  )
}
