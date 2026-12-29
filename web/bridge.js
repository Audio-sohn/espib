/*
 * Talks to the terminal of the bridge (++ commands) over Web Serial.
 *
 * The terminal does not mark the end of a reply. It handles one line after the
 * other, so every command is followed by ++ver: its answer is the end mark.
 */
const VERSION = /^ESPIB GPIB-USB controller, .*version (.+)$/;

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export class Bridge {
  #port;
  #reader;
  #reading;
  #lines = [];
  #wake = () => {};
  #closed = false;

  constructor(port) {
    this.#port = port;
  }

  /* Returns the firmware version */
  async open() {
    await this.#port.open({ baudRate: 115200 });
    this.#reading = this.#read();
    try {
      /* The bridge may still be starting, and an earlier user may have left echo on */
      for (let i = 0; i < 5 && !this.#closed; i++) {
        await this.#send("\n++verbose 0\n++ver\n");
        const version = await this.#until(VERSION, 1500);
        if (version) {
          await sleep(300);     /* answers to earlier attempts */
          this.#lines = [];
          return version.match[1];
        }
      }
      throw new Error("No answer from ESPIB. Is this the native USB port of the board, and is the firmware installed?");
    } catch (err) {
      await this.close();
      throw err;
    }
  }

  async close() {
    this.#closed = true;
    await this.#reader?.cancel().catch(() => {});
    await this.#reading;
    await this.#port.close().catch(() => {});
  }

  /* Returns the lines of the reply */
  async command(text, timeout = 5000) {
    if (/[\r\n\x1b]/.test(text)) {
      throw new Error("Control characters are not possible here");
    }
    await this.#send(`++${text}\n++ver\n`);
    const end = await this.#until(VERSION, timeout);
    if (!end) {
      throw new Error(this.#closed ? "The bridge was disconnected" : "The bridge does not answer");
    }
    return end.before;
  }

  async scan() {
    return parseScan(await this.command("wifi scan", 20000));
  }

  async status() {
    return parseStatus(await this.command("wifi"));
  }

  /* An empty password means an open network */
  async join(ssid, password) {
    check(await this.command(`wifi ssid ${ssid}`));
    check(await this.command(password ? `wifi pass ${password}` : "wifi open", 10000));
  }

  async #send(text) {
    const writer = this.#port.writable.getWriter();
    try {
      await writer.write(new TextEncoder().encode(text));
    } finally {
      writer.releaseLock();
    }
  }

  async #read() {
    const decoder = new TextDecoder();
    let rest = "";

    this.#reader = this.#port.readable.getReader();
    try {
      for (;;) {
        const { value, done } = await this.#reader.read();
        if (done) {
          break;
        }
        const parts = (rest + decoder.decode(value, { stream: true })).split(/\r?\n/);
        rest = parts.pop();
        this.#lines.push(...parts);
        this.#wake();
      }
    } catch {
      /* unplugged */
    } finally {
      this.#reader.releaseLock();
      this.#closed = true;
      this.#wake();
    }
  }

  /* Waits for a line and removes it and everything before it */
  async #until(pattern, timeout) {
    const deadline = Date.now() + timeout;

    for (;;) {
      const i = this.#lines.findIndex((line) => pattern.test(line));
      if (i >= 0) {
        const taken = this.#lines.splice(0, i + 1);
        return { match: taken.pop().match(pattern), before: taken };
      }
      const left = deadline - Date.now();
      if (left <= 0 || this.#closed) {
        return null;
      }
      await new Promise((resolve) => {
        const timer = setTimeout(resolve, left);
        this.#wake = () => {
          clearTimeout(timer);
          resolve();
        };
      });
    }
  }
}

function check(lines) {
  const error = lines.find((line) => line.startsWith("error: "));
  if (error) {
    throw new Error(error.slice(7));
  }
}

/* Strongest first, every name once */
export function parseScan(lines) {
  const found = new Map();

  check(lines);
  for (const line of lines) {
    const m = line.match(/^ *(-?\d+) dBm  (.+?)(  \(open\))?$/);
    if (m && !(found.get(m[2])?.rssi >= Number(m[1]))) {
      found.set(m[2], { ssid: m[2], rssi: Number(m[1]), open: Boolean(m[3]) });
    }
  }
  return [...found.values()].sort((a, b) => b.rssi - a.rssi);
}

export function parseStatus(lines) {
  const find = (pattern) => lines.map((line) => line.match(pattern)).find(Boolean)?.[1];

  return {
    ssid: find(/^network: (.+)$/),
    ip: find(/^connected, address ([\d.]+)/),
    failure: find(/^not connected, (.+)$/),
  };
}
