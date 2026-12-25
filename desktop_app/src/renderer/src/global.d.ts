import type { FatagApi } from '../../preload/index'

declare global {
  interface Window {
    /** Exposed by src/preload/index.ts through contextBridge. */
    fatag: FatagApi
  }
}

export {}
