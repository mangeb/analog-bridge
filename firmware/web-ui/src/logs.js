/**
 *  Analog Bridge — Log list and downloads
 *
 *  The logger serves one list or one download at a time, and none while it is
 *  recording. So the list loads when the page is opened, again after a new
 *  recording, or when asked for, and is never polled.
 */
const $ = id => document.getElementById(id);
const IDLE = 'Keep the key on until a download has finished: the logger loses power with the ignition. Starting a recording cancels it.';
const TIMEOUT_MS = 20000;

let fresh = false, loading = false, failure = '', logs = null;
let state = null, open = false; // state: true recording, false not, null no connection

const size = bytes => (bytes >= 1e6 ? (bytes / 1e6).toFixed(1) + ' MB' : Math.max(1, Math.round(bytes / 1e3)) + ' kB');
const date = seconds => (seconds > 0
  ? new Date(seconds * 1000).toLocaleString([], { dateStyle: 'medium', timeStyle: 'short' }) : 'No date');

function show() {
  const usable = state === false;
  $('logs').classList.toggle('off', !usable);
  $('logs').inert = !usable;
  $('logs-load').disabled = !usable || loading;
  $('logs-load').textContent = failure ? 'Try again' : 'Refresh list';
  $('logs-note').classList.toggle('failed', usable && !loading && !!failure);
  $('logs-note').textContent = state === null ? 'Not connected to the logger.'
    : state ? 'Stop recording to get logs.'
      : loading ? 'Reading the SD card.'
        : failure || (logs?.length === 0 ? 'No logs on the card yet.' : IDLE);
}

function fill() {
  $('logs').replaceChildren(...logs.map(log => {
    const link = document.createElement('a'), part = (tag, text) => Object.assign(document.createElement(tag), { textContent: text });
    link.href = '/api/log?name=' + encodeURIComponent(log.name);
    link.download = log.name; // an error then can't replace the dash with a page of text
    link.append(part('b', date(log.time)), part('small', `${log.name}, ${size(log.size)}`), part('span', 'Download'));
    const item = document.createElement('li');
    item.append(link);
    return item;
  }));
}

async function load() {
  if (loading || state !== false) return;
  loading = true;
  failure = '';
  show();
  const stop = new AbortController(), timer = setTimeout(() => stop.abort(), TIMEOUT_MS);
  try {
    const answer = await fetch('/api/logs', { signal: stop.signal, cache: 'no-store' });
    if (answer.ok) {
      // Cut short by a recording, this does not parse
      logs = (await answer.json()).sort((a, b) => b.time - a.time || b.name.localeCompare(a.name));
      fresh = true;
      fill();
    } else {
      failure = { 409: 'The logger is still recording.', 503: 'Another list or download is running. Wait for it to finish.',
        500: 'The logger cannot read the SD card. Check that one is in.' }[answer.status] || 'The logger could not list its logs.';
    }
  } catch {
    failure = 'The list did not arrive.';
  }
  clearTimeout(timer);
  loading = false;
  show();
}

/** recording: true, false, or null when there is no connection */
export function logsState(recording) {
  if (recording === state) return;
  if (recording) fresh = false; // there will be a new log
  state = recording;
  show();
  if (open && !fresh && !failure) load();
}

export function logsOpen(isOpen) {
  if (isOpen && !open) { failure = ''; if (!fresh) load(); }
  open = isOpen;
  show();
}

$('logs-load').addEventListener('click', load);
show();
