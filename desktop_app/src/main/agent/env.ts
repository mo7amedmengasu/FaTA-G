import { config } from 'dotenv'
import { existsSync } from 'fs'
import { join, resolve } from 'path'

/**
 * Loads the assistant's credentials from a .env file.
 *
 * The key is a credential, so it is read from a file git is told to ignore
 * rather than being committed or hard-coded. Values already present in the
 * real environment win, so `OPENAI_API_KEY=... npm run dev` still overrides
 * the file.
 */

const FILENAME = '.env'

/** Where a .env may live, nearest the app first. */
function candidates(appPath: string): string[] {
  const roots = [
    appPath,
    resolve(appPath, '..'),
    resolve(appPath, '../..'),
    process.cwd(),
    resolve(process.cwd(), '..')
  ]
  return [...new Set(roots)].map((root) => join(root, FILENAME))
}

export interface DotenvOutcome {
  /** The file that was read, if any. */
  path: string | null
}

export function loadDotenv(appPath: string): DotenvOutcome {
  for (const path of candidates(appPath)) {
    if (!existsSync(path)) continue
    // `override: false` keeps a real environment variable ahead of the file.
    const result = config({ path, override: false, quiet: true })
    if (!result.error) return { path }
  }
  return { path: null }
}

/**
 * A credential is only usable if it is a non-empty value that is not one of the
 * placeholders shipped in .env.example. Treating a placeholder as real would
 * replace a working stored key with a string that cannot authenticate.
 */
export function usableKey(value: string | undefined): string | undefined {
  const trimmed = value?.trim()
  if (!trimmed) return undefined
  const placeholder = /^(sk-|)(your|xxx|placeholder|changeme|replace)/i.test(trimmed) ||
    trimmed === 'sk-...'
  return placeholder ? undefined : trimmed
}
