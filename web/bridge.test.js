import assert from "node:assert/strict";
import { describe, test } from "node:test";
import { Bridge, parseScan, parseStatus } from "./bridge.js";

/* A port with a bridge behind it. Sends its replies in small pieces. */
function fakePort(replies, { silent = 0, noise = "" } = {}) {
  let out, rest = "";
  const seen = [];
  const send = (text) => {
    for (const part of text.match(/[^]{1,7}/g) ?? []) {
      out.enqueue(new TextEncoder().encode(part));
    }
  };
  return {
    seen,
    async open() {
      this.readable = new ReadableStream({ start(c) { out = c; } });
      this.writable = new WritableStream({
        write(chunk) {
          if (silent-- > 0) {
            return;
          }
          const lines = (rest + new TextDecoder().decode(chunk)).split("\n");
          rest = lines.pop();
          for (const line of lines.filter(Boolean)) {
            seen.push(line);
            send(line === "++ver"
              ? "ESPIB GPIB-USB controller, Prologix compatible, version v1.2.3\r\n"
              : (replies[line] ?? ""));
          }
        },
      });
      send(noise);
    },
    async close() { this.isClosed = true; },
  };
}

describe("bridge", { concurrency: true }, () => {
  test("version, also after boot messages and lost input", async () => {
    const bridge = new Bridge(fakePort({}, { silent: 1, noise: "I (24) boot: ESP-IDF\r\nhalf a li" }));
    assert.equal(await bridge.open(), "v1.2.3");
    await bridge.close();
  });

  test("scan: strongest first, no duplicates, spaces and umlauts", async () => {
    const bridge = new Bridge(fakePort({
      "++wifi scan": " -71 dBm  My Network\r\n -40 dBm  Büro\r\n -55 dBm  My Network\r\n -80 dBm  Guest  (open)\r\n",
    }));
    await bridge.open();
    assert.deepEqual(await bridge.scan(), [
      { ssid: "Büro", rssi: -40, open: false },
      { ssid: "My Network", rssi: -55, open: false },
      { ssid: "Guest", rssi: -80, open: true },
    ]);
    await bridge.close();
  });

  test("join sends name and password unchanged", async () => {
    const port = fakePort({
      "++wifi ssid My  Net+": "now enter ++wifi pass <password>, or ++wifi open\r\n",
      "++wifi pass a b+c\\d ef": "stored, connecting, see ++wifi\r\n",
    });
    const bridge = new Bridge(port);
    await bridge.open();
    await bridge.join("My  Net+", "a b+c\\d ef");
    await bridge.join("Open", "");
    assert.deepEqual(port.seen.filter((l) => l.startsWith("++wifi")),
      ["++wifi ssid My  Net+", "++wifi pass a b+c\\d ef", "++wifi ssid Open", "++wifi open"]);
    await bridge.close();
  });

  test("errors of the bridge are reported", async () => {
    const bridge = new Bridge(fakePort({ "++wifi pass 12345678": "error: ESP_FAIL\r\n" }));
    await bridge.open();
    await assert.rejects(bridge.join("x", "12345678"), /ESP_FAIL/);
    await assert.rejects(bridge.join("x\n++rst", ""), /Control characters/);
    await bridge.close();
    assert.throws(() => parseScan(["error: ESP_ERR_WIFI_STATE"]), /WIFI_STATE/);
  });

  test("another device: gives up and frees the port", async () => {
    const port = fakePort({}, { silent: Infinity });
    await assert.rejects(new Bridge(port).open(), /No answer/);
    assert.ok(port.isClosed);
  });

  test("status", () => {
    assert.deepEqual(parseStatus(["network: Lab", "connected, address 10.0.0.7, signal -50 dBm"]),
      { ssid: "Lab", ip: "10.0.0.7", failure: undefined });
    assert.equal(parseStatus(["network: Lab", "connected, no address yet"]).ip, undefined);
    assert.equal(parseStatus(["network: Lab", "not connected, network not found"]).failure, "network not found");
    assert.equal(parseStatus(["off, no network configured"]).ssid, undefined);
  });
});
