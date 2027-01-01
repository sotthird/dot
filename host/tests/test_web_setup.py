"""Runs the setup page's half of the protocol (setup/index.html) in Node against a fake device."""

import re
import shutil
import subprocess
from pathlib import Path

import pytest

PAGE = Path(__file__).parents[2] / "setup" / "index.html"

CHECKS = r"""
const assert = require("node:assert/strict");
const quick = { reply: 60, ready: 90, join: 200, token: 200, scan: 200, poll: 1, hello: 30 };

function fake(answer) {
  const sent = [];
  const device = new Device(async (text) => {
    sent.push(text.trimEnd());
    for (const line of [].concat(answer(text.trimEnd(), sent) ?? []))
      setTimeout(() => device.receive("I (1) wifi: noise\r\n" + line + "\r\n"), 1);
  }, quick);
  return { device, sent };
}
const status = (wifi, ssid, fail, failSsid, token) =>
  ["CFG:STATUS", wifi, toHex(ssid), fail, toHex(failSsid), token].join("|");

(async () => {
  assert.equal(fromHex(toHex("Café|1")), "Café|1");
  assert.equal(fromHex("zz"), null);

  // Joining, with a line that arrives in pieces
  let polls = 0;
  let { device, sent } = fake((line) =>
    line !== "CFG:STATUS" ? "CFG:OK"
      : status(++polls < 3 ? "joining" : "connected", "Café", "none", "", "ok"));
  await device.addNetwork("Café", "a|bcdefg");
  assert.equal(sent[0], "CFG:wifi_add|436166c3a9|617c626364656667");
  assert.equal(await device.join("Café"), "none");
  const whole = device.ask("x", (l) => (l === "APP:usage" ? l : undefined), 60);
  await sleep(5); device.receive("APP:us"); device.receive("age\n");
  assert.equal(await whole, "APP:usage");

  // A failure counts only for the network that was asked for
  polls = 0;
  ({ device } = fake((line) =>
    line !== "CFG:STATUS" ? "CFG:OK"
      : status("joining", "", "password", ++polls < 3 ? "Other" : "Home", "none")));
  assert.equal(await device.join("Home"), "password");
  assert.equal(polls, 3);

  // A garbled status is asked for again; one after another, answers are not mixed up
  let garbled = true;
  ({ device } = fake((line) => {
    if (line !== "CFG:STATUS") return "CFG:OK";
    if (garbled) { garbled = false; return "CFG:STATUS|conn"; }
    return status("connected", "Home", "none", "", "rejected");
  }));
  const [s, ok] = await Promise.all([device.status(), device.send("token_test")]);
  assert.equal(s.ssid, "Home");
  assert.equal(ok, true);
  assert.equal(await device.testToken(), "rejected");

  // An answer that the log ran into, and one lost altogether, are asked for again
  let lost = 1;
  ({ device, sent } = fake(() => (lost-- > 0 ? "I (5) wifi: CFG" : "I (6) wi CFG:OK")));
  assert.equal(await device.send("token_test"), true);
  assert.equal(sent.length, 2);

  // A late answer to one command is not taken for the next one's
  ({ device } = fake(() => ["CFG:OK|wifi_add", "CFG:ERR|wifi_join"]));
  assert.equal(await device.send("wifi_join", "00"), false);

  // Names that are not UTF-8 stay apart, and go back as they came
  ({ device, sent } = fake((line) => (line === "CFG:NEARBY"
    ? ["CFG:NET|d6d0cec4|-50|personal|0", "CFG:NET|b1b1bea9|-60|personal|0", "CFG:NEARBY|2"] : "CFG:OK")));
  const odd = await device.nearby();
  assert.equal(new Set(odd.map((n) => n.ssid)).size, 2);
  await device.addNetwork(odd[0].ssid, "");
  assert.equal(sent.at(-1), "CFG:wifi_add|d6d0cec4|");

  // After a restart: the same port, or the one that is new, never another that was there before
  assert.equal(samePort("B", ["A", "B"], ["A", "B"]), "B");
  assert.equal(samePort("B", ["A", "B"], ["A"]), "B");
  assert.equal(samePort("B", ["A", "B"], ["A", "B2"]), "B2");
  assert.throws(() => samePort("B", ["A", "B"], ["A", "B2", "C"]), /choose one/);

  // A device that stops reading does not hang the page
  device = new Device(() => new Promise(() => {}), quick);
  await assert.rejects(device.send("token_test"), /stopped answering/);

  // Networks in range: waits while busy, and asks again if a line was garbled
  const net = (ssid, rssi, kind, saved) => ["CFG:NET", toHex(ssid), rssi, kind, saved].join("|");
  let looks = 0;
  ({ device } = fake((line) => {
    if (line !== "CFG:NEARBY") return "CFG:OK";
    looks++;
    if (looks === 1) return "CFG:NEARBY|busy";
    if (looks === 2) return [net("Home", -50, "personal", 1), "CFG:NET|zz", "CFG:NEARBY|2"];
    return [net("Home", -50, "personal", 1), net("Café|", -80, "open", 0), "CFG:NEARBY|2"];
  }));
  assert.deepEqual(await device.nearby(), [
    { ssid: "Home", rssi: -50, kind: "personal", saved: true },
    { ssid: "Café|", rssi: -80, kind: "open", saved: false }]);
  assert.equal(looks, 3);
  ({ device } = fake((line) => (line === "CFG:NEARBY" ? "CFG:NEARBY|0" : "CFG:OK")));
  assert.deepEqual(await device.nearby(), []);
  ({ device } = fake(() => "CFG:ERR"));
  assert.equal(await device.nearby(), null);
  ({ device } = fake((line) => (line === "CFG:NEARBY" ? "CFG:NEARBY|busy" : "CFG:OK")));
  assert.equal(await device.nearby(), null);

  // Tokens as people paste them
  const good = "sk-ant-oat01-" + "aB3_-".repeat(19);
  assert.equal(findToken(`  ${good}\n`), good);
  assert.equal(findToken(`${good.slice(0, 70)}\n  ${good.slice(70)}\n`), good);
  for (let width = 40; width < 130; width++) {
    const pieces = good.match(new RegExp(`.{1,${width}}`, "g"));
    assert.equal(findToken(pieces.join("   ")), good);
    assert.equal(findToken(pieces.join("\n  ") + "\n\nStore it safely"), good);
  }
  assert.equal(findToken(`Your token:\n${good}\nStore it safely`), good);
  assert.equal(findToken(`export T="${good}"`), good);
  assert.throws(() => findToken(good.slice(0, 40)), /cut off/);
  assert.throws(() => findToken("sk-ant-api03-abc"), /API key/);
  assert.throws(() => findToken(""), /not the token/);

  // Limits, and lines that would smuggle in a second command
  ({ device, sent } = fake(() => "CFG:OK"));
  await device.addNetwork("x".repeat(32), "f".repeat(64));
  await device.saveToken("z".repeat(199));
  assert.ok(Math.max(...sent.map((l) => l.length)) < 256); // LINE_BYTES in serial_link.c
  await assert.rejects(device.addNetwork("é".repeat(17), ""), /too long/);
  await assert.rejects(device.addNetwork("x", "y".repeat(65)), /too long/);
  await assert.rejects(device.addNetwork("x", "g".repeat(64)), /too long/); // only a hex key
  await assert.rejects(device.addNetwork("x", "short"), /at least 8/);
  await assert.rejects(device.saveToken("a\nCFG:token_test"), /line break/);

  // Refusals, silence and unplugging
  ({ device } = fake(() => "CFG:ERR"));
  await assert.rejects(device.addNetwork("ninth", ""), /holds 8/);
  await assert.rejects(device.status(), /older firmware/);
  ({ device } = fake(() => null));
  await assert.rejects(device.ready(), /not answering/);
  await assert.rejects(device.send("token_test"), /stopped answering/);
  const pending = device.send("token_test");
  await sleep(1); device.lost();
  await assert.rejects(pending, /unplugged/);
  await assert.rejects(device.status(), /unplugged/);
  console.log("ok");
})();
"""


@pytest.mark.skipif(shutil.which("node") is None, reason="needs Node")
def test_protocol(tmp_path):
    protocol = re.search(r'<script id="protocol">(.*?)</script>', PAGE.read_text(), re.S)
    assert protocol
    script = tmp_path / "check.js"
    script.write_text(protocol.group(1) + CHECKS)
    done = subprocess.run(["node", script], capture_output=True, text=True, timeout=30)
    assert done.stdout == "ok\n", done.stderr


def test_page_loads_and_sends_nothing():
    page = PAGE.read_text()
    assert "default-src 'none'" in page and "connect-src" not in page
    assert not re.search(r"""(?:src|href)=|https?://""", page)
