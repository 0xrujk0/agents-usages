import {parseArgs} from 'node:util';

export function usageError(usage) {
  // Do not echo arbitrary arguments into the terminal or launchd log.
  console.error(`Invalid arguments. Usage: ${usage}`);
  process.exit(2);
}

export function readOptions(usage, options = {}) {
  let parsed;
  try {
    parsed = parseArgs({options, strict: true, allowPositionals: false, tokens: true});
  } catch (error) {
    if (error.code?.startsWith('ERR_PARSE_ARGS_')) usageError(usage);
    throw error;
  }
  // parseArgs normally keeps the last value of a repeated option.
  const seen = new Set();
  for (const token of parsed.tokens) {
    if (token.kind !== 'option' || seen.has(token.name)) usageError(usage);
    seen.add(token.name);
  }
  return parsed.values;
}

export function isProvider(value) {
  return value === 'codex' || value === 'claude';
}
