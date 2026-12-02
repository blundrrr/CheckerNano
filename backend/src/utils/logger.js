'use strict';

const LEVELS = { debug: 10, info: 20, warn: 30, error: 40 };
const threshold = LEVELS[(process.env.LOG_LEVEL || 'info').toLowerCase()] || LEVELS.info;

function redact(value) {
  return String(value).replace(/(api-key=)[^&\s"']+/gi, '$1***');
}

function write(level, args) {
  if (LEVELS[level] < threshold) return;
  const line = `${new Date().toISOString()} ${level.toUpperCase().padEnd(5)} ${args.map(redact).join(' ')}`;
  (level === 'error' || level === 'warn' ? console.error : console.log)(line);
}

module.exports = {
  redact,
  debug: (...a) => write('debug', a),
  info: (...a) => write('info', a),
  warn: (...a) => write('warn', a),
  error: (...a) => write('error', a)
};
