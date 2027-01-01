import { Bridge } from "./bridge.js";

/* Native USB of the ESP32-S3, and the USB chips on boards with a classic ESP32 */
const USB_VENDORS = [
  0x303a,   /* Espressif */
  0x10c4,   /* Silicon Labs CP210x */
  0x1a86,   /* WCH CH34x, CH910x */
  0x0403,   /* FTDI */
];
const CONNECT_MS = 30000;
const FAILURES = 5;     /* the bridge retries by itself, so one failure means little */

const $ = (id) => document.getElementById(id);
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

let bridge = null;

function say(text, kind = "") {
  $("status").textContent = text;
  $("status").className = kind;
}

function showAddress(ip) {
  const pad = Math.min(30, Math.max(1, Number($("pad").value) || 1));

  $("snippet").textContent = `import pyvisa

rm = pyvisa.ResourceManager("@py")
dev = rm.open_resource("TCPIP0::${ip}::gpib0,${pad}::INSTR")
print(dev.query("*IDN?"))`;
}

/* Runs one action at a time and shows what went wrong */
async function run(action) {
  const buttons = document.querySelectorAll("#wifi button");

  buttons.forEach((b) => (b.disabled = true));
  try {
    await action();
  } catch (err) {
    if (err.name === "NotFoundError") {
      say("No port selected. On an ESP32-S3, use the native USB port, not the one labelled UART or COM.");
    } else if (err.name === "NetworkError" || err.name === "InvalidStateError") {
      say("The port could not be opened. Close the installer and any other program that uses it.", "bad");
    } else {
      say(err.message, "bad");
    }
  } finally {
    buttons.forEach((b) => (b.disabled = false));
  }
}

async function scan() {
  say("Searching for networks …");
  const networks = await bridge.scan();
  $("networks").replaceChildren(...networks.map((n) => {
    const option = document.createElement("option");
    option.value = n.ssid;
    option.label = `${n.rssi} dBm${n.open ? ", open" : ""}`;
    return option;
  }));
  say(networks.length ? `${networks.length} networks found. Select one or type its name.`
                      : "No networks found. The bridge only sees 2.4 GHz.");
}

async function connect() {
  const port = await navigator.serial.requestPort({
    filters: USB_VENDORS.map((usbVendorId) => ({ usbVendorId })),
  });

  await bridge?.close();
  bridge = null;
  $("form").hidden = true;
  say("Connecting …");
  const next = new Bridge(port);
  const version = await next.open();
  bridge = next;
  $("version").textContent = `ESPIB ${version}`;
  $("form").hidden = false;

  const state = await bridge.status();
  if (state.ip) {
    address = state.ip;
    showAddress(address);
    say(`Already connected to ${state.ssid}, address ${state.ip}.`, "good");
  } else {
    await scan();
  }
}

let address = "192.168.1.50";

async function join() {
  const ssid = $("ssid").value, password = $("password").value;
  const bytes = new TextEncoder().encode(ssid).length;

  if (bytes < 1 || bytes > 32) {
    throw new Error("A network name has 1 to 32 characters.");
  }
  if (password && (password.length < 8 || password.length > 64)) {
    throw new Error("A password has 8 to 64 characters. Leave it empty for an open network.");
  }
  say(`Connecting to ${ssid} …`);
  await bridge.join(ssid, password);

  const deadline = Date.now() + CONNECT_MS;
  let failures = 0, state = {};
  while (Date.now() < deadline && failures < FAILURES) {
    await sleep(1000);
    state = await bridge.status();
    if (state.ip) {
      address = state.ip;
      showAddress(address);
      $("password").value = "";
      say(`Connected. The address of the bridge is ${address}.`, "good");
      return;
    }
    failures = state.failure ? failures + 1 : 0;
  }
  throw new Error(`Not connected: ${state.failure ?? "no address received"}.`);
}

$("connect").addEventListener("click", () => run(connect));
$("scan").addEventListener("click", () => run(scan));
$("form").addEventListener("submit", (e) => {
  e.preventDefault();
  run(join);
});
$("show").addEventListener("change", (e) => {
  $("password").type = e.target.checked ? "text" : "password";
});
$("pad").addEventListener("input", () => showAddress(address));
showAddress(address);

if (!("serial" in navigator)) {
  $("connect").disabled = true;
  say("This browser has no Web Serial. Use a current Chrome, Edge or Firefox on a computer.", "bad");
}

fetch("firmware/manifest.json").then((r) => r.json()).then((m) => {
  $("release").textContent = m.version;
}).catch(() => {
  $("release").textContent = "not available";
});
