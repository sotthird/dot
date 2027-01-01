# usage

Claude Code usage, in two views.

**Home.** A small critter stands above a slim bar, the 5-hour percentage and
when it resets (or what is wrong). Tap for the meter. Left alone for 20 seconds, the
meter fills the screen; a minute later the screen goes back home. Every 5 minutes the meter visits on its own for 30 seconds.

**The critters** take turns, a week each: when the 7-day window resets, one walks off and the next
walks in. The device remembers whose turn it is. They are Tuft (a yellow block that flies with its
sprout), Blip (a teal drop that spins), Nook (a violet arch that dances), Wink (pink, with ears and
one big eye, that sways) and Bop (blue, that waves its mitts). It takes a login with a 7-day window:
without one, the same critter stays.

Each strolls, hops, stretches, does its own trick and looks in from the edge of the screen. On the meter it does so on top of the 5-hour bar, and peeks over the 7-day card. It gets
sleepier as the 5 hours are used: calmer from 50%, drowsy with short naps from 80%, and in bed at
100% until the window resets.

**The meter** has a line with today's tokens and message count, a large card for the last 5 hours
and a smaller one for the last 7 days. A card shows your real plan utilization as an odometer in
Space Mono, a bar of 20 blocks running from green through amber (50%) to red (80%), when the window
resets ("Resets in 4h 55m") and where your pace leads. Every 40 seconds the card's name, "5 hours"
or "7 days", takes the reset time's place for 4 seconds.

**Pace.** The bottom right of a card says
where your average pace since the window started leads: "On pace for 74%", or "Full in 1h 1m" if
you would run out before the reset. Faint blocks show where you would end up. It is left out for
the first 10% of a window, and for old readings.

**Motion.** On the meter a new reading rolls the digits and fills the bar to it. A light sweeps along the filled
blocks every 3 seconds, and scans back and forth while a refresh is on its way. Everything stops
while another app is on screen.

**Old readings.** The countdowns keep running between updates. After 4 minutes without a new
reading the cards dim and the top line says how old they are, or why, in standalone mode.

**Touch.** Tap the meter to refresh right away, from the host or, without one, from the device.
Taps are limited: at most 3 a minute and never within 5 seconds of the last one. A tap over the
limit shows "Easy: try again in Ns" and sends nothing.

**When Claude does not answer.** Both the host and the device try less and less often, up to every
5 minutes, and wait as long as a `Retry-After` in the answer says, up to an hour. A tap does not cut
that short. If the plan is used up, the refusal still carries the numbers, and they are shown.

Off by default: turn it on under *Dot: Apps* in menuconfig.

## Where the numbers come from

There are two ways in, and either is enough:

| | Over USB, from `dot-host` | Over Wi-Fi, by the device |
| --- | --- | --- |
| Needs | the cable and a computer signed in to Claude Code | a network and a token of its own |
| Asks | Claude Code, or else the API | the API |
| Shows | percentages, resets and token counts | percentages and resets |

USB goes first: while a host sends your real plan utilization, the device does not use its token.
When the cable is unplugged the device takes over within about 10 seconds, and when a host stops
without that, after two minutes. A host that cannot read the utilization does not get in the way: the device keeps
asking by itself, and a line without it never replaces a reading less than 4 minutes old. If the
device's token is rejected one day, plugging in the cable still works.

## Host

No extra packages and no setup beyond being signed in to Claude Code on the same computer.

```bash
dot-host usage
dot-host install     # or: run it in the background from login on (Linux)
```

Once a minute the host gets your utilization from the first of these that works:

1. **Claude Code**, with `claude -p /usage`. No session has to be open. It costs nothing and Claude
   Code looks after its own login. The answer is text for people, so a future version may word it in
   a way dot cannot read. After a failure it is left alone for 5 minutes while the next way works.
2. **The API**, with Claude Code's login token from `~/.claude/.credentials.json` (or under
   `$CLAUDE_CONFIG_DIR`): one 1-token request to `api.anthropic.com`, whose
   `anthropic-ratelimit-unified-5h/7d-*` headers carry the numbers, which is how Clawdmeter reads
   them. The token is sent only to Anthropic, is never printed, and is never refreshed by dot. The
   request counts against your plan, though only barely. On macOS the token lives in the Keychain,
   so only the first way works there.

The host's output says which one it uses. Accounts without 5-hour/7-day windows (Enterprise) fall
back as below.

The token counts come from the transcripts in `~/.claude/projects`, rescanned every 30 seconds.
Each message is counted once; input, output and cache-creation tokens are summed, and cache reads
are left out because they re-read the same context. "Today" is the host's local calendar day.

**Fallback.** When neither works (not signed in on this computer, offline), the percentages are measured against budgets you set in `host/.env` (or the
environment; `python-dotenv` is read if installed), and no reset times are shown:

```
CLAUDE_5H_LIMIT=2000000
CLAUDE_7D_LIMIT=30000000
```

With neither, a card shows the token count and "no usage data".

## Standalone (no host)

For a device that works without `dot-host` running. On a Wi-Fi board (AMOLED) it is on by default.
Set it up once, over USB:

```bash
pio run -e amoled_2_16 -t upload     # flash as usual
dot-host setup                       # choose Wi-Fi networks, sign in to Claude
```

Without Python, open [`setup/index.html`](../../../../setup/index.html) in Chrome or Edge instead.

Setup signs in with `claude setup-token` and passes the token on, or takes one you paste. Nothing
secret is printed by setup itself, though `claude` shows the token it makes. From then on, once a
minute, the device sends the same 1-token request as the host does and shows the 5-hour and 7-day
percentages and reset times, using the reply's `Date` header as its clock (no SNTP). Switching
between networks is described in the [main README](../../../../README.md#wi-fi-amoled).

- To paste a token, make it with `claude setup-token` on any computer where you are signed in (it
  starts with `sk-ant-oat01-`). Do not copy `.credentials.json`: that token expires within hours and refreshing
  it from the device would log Claude Code out.
- Nothing secret is in the firmware image, the build or the repository. The values sit unencrypted
  in the device's flash, so treat the device like a password.
- Token counts and the message count need the transcripts, so they are not shown; the title reads
  "Claude plan usage".
- The 5-second tap limit counts the automatic requests too.
- The top line says "Plug in, run dot-host setup" (no network or no token; on a
  cable, "Start dot-host on computer"), "No Wi-Fi", "Token rejected" or, once the
  reading is old, "Can't reach Claude". A failed request is retried after about 10 s,
  doubling up to 5 minutes. A rejected token is not retried until it changes, or you tap.
- While `dot-host usage` sends the plan utilization over USB, the device stays quiet; see
  [above](#where-the-numbers-come-from).

## Protocol

```
US:S|<today>|<5h>|<7d>|<messages today>|<5h %>|<7d %>|<5h reset min>|<7d reset min>|<week>
```

The token counts are already abbreviated by the host. The percentages are whole numbers and the
reset times are minutes; `-1` means unknown. The week is a number that goes up with every reset of
the 7-day window; it is left out when unknown. For example `US:S|894.2k|557.5k|2.6M|104|28|9|295|9000|2974`.
Standalone mode feeds the same line to itself with `--` for the token counts. The device also accepts the shorter older forms. A tap while a host is feeding the app sends
`CMD:usage_refresh`.

## Files

- Firmware: [`usage.c`](usage.c) (parsing), [`usage_standalone.c`](usage_standalone.c) (on-device fetch), [`usage_math.h`](usage_math.h) (back-off and projection), [`usage_digits.c`](usage_digits.c) (the odometer), [`usage_bar.c`](usage_bar.c) (the blocks), [`usage_buddy.c`](usage_buddy.c) (the critters), [`fonts/`](fonts/), [`usage_ui.c`](usage_ui.c) (the screen)
- Host: [`host/dot_host/apps/usage.py`](../../../../host/dot_host/apps/usage.py)

`dot-host setup` uses `CFG:` lines of its own, handled whichever app is on screen; they are described
in [`setup_link.h`](../../setup_link.h).

## Fonts

The percentages use [Space Mono](https://github.com/googlefonts/spacemono) Bold, under the
[SIL Open Font License](fonts/OFL.txt). Only `0-9 % . - k M` are built in. To remake a size, from
`SpaceMono-Bold.ttf`:

```bash
npx lv_font_conv@1.5.3 --font SpaceMono-Bold.ttf --symbols '0123456789%.-kM' --size 92 --bpp 4 \
    --format lvgl --no-compress --lv-include lvgl.h --lv-font-name usage_font_92 -o usage_font_92.c
```

Then put `/* clang-format off */` on the first line. The other size is 34.
