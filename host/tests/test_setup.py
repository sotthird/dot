import pytest

from dot_host import claude_token, setup, wifi_networks
from dot_host.setup import Device, Network, SetupError

TOKEN = claude_token.PREFIX + "aB3_-" * 19


class FakeDevice:
    """A serial port with the firmware's side of the protocol behind it."""

    def __init__(self, in_range=(), good_token=TOKEN):
        self.in_range = dict(in_range)  # name to password
        self.good_token = good_token
        self.saved = {}
        self.token = ""
        self.token_state = "untested"
        self.wifi = ("off", "")
        self.fail = ("none", "")
        self.written = []
        self.replies = []

    def flush(self):
        pass

    def reset_input_buffer(self):
        self.replies.clear()

    def readline(self):
        return (self.replies.pop(0) if self.replies else "").encode()

    def write(self, data):
        line = data.decode().rstrip("\n")
        self.written.append(line)
        self.replies.append("I (123) wifi: log noise\n")
        if line == "HELLO":
            self.replies.append("APP:usage\n")
        elif line == "CFG:STATUS":
            token = self.token_state if self.token else "none"
            fields = (self.wifi[0], setup._hex(self.wifi[1]), self.fail[0])
            self.replies.append(
                "|".join(("CFG:STATUS", *fields, setup._hex(self.fail[1]), token)) + "\n"
            )
        else:
            key, *values = line.removeprefix("CFG:").split("|", 1)
            answer = "OK" if self.handle(key, *values) else "ERR"
            self.replies.append(f"CFG:{answer}|{key}\n")

    def handle(self, key, value=""):
        if key == "wifi_add":
            ssid, password = (setup._unhex(v) for v in value.split("|"))
            if len(self.saved) >= 8 and ssid not in self.saved:
                return False
            self.saved[ssid] = password
        elif key == "wifi_join":
            ssid = setup._unhex(value)
            if ssid not in self.in_range:
                self.fail = ("not_found", ssid)
            elif self.in_range[ssid] != self.saved[ssid]:
                self.fail = ("password", ssid)
            else:
                self.fail = ("none", "")
                self.wifi = ("connected", ssid)
        elif key == "claude_tok":
            self.token = value
        elif key == "token_test":
            self.token_state = "ok" if self.token == self.good_token else "rejected"
        else:
            return False
        return True


@pytest.fixture(autouse=True)
def quick(monkeypatch):
    monkeypatch.setattr(setup, "POLL_INTERVAL", 0)


@pytest.fixture
def answers(monkeypatch):
    """Queue what the user types; every prompt is recorded."""
    queue, prompts = [], []

    def ask(prompt, secret=False):
        prompts.append(prompt)
        return queue.pop(0)

    monkeypatch.setattr(setup, "ask", ask)
    queue_and_prompts = (queue, prompts)
    return queue_and_prompts


def known(monkeypatch, networks, passwords):
    monkeypatch.setattr(setup, "saved_networks", lambda: networks)
    monkeypatch.setattr(setup, "saved_password", lambda n: passwords.get(n.ssid, ""))


def test_first_setup_takes_two_enters(monkeypatch, answers, capsys):
    known(monkeypatch, [Network("Home", "u1", current=True)], {"Home": "hunter2|é"})
    monkeypatch.setattr(claude_token, "can_create", lambda: True)
    monkeypatch.setattr(claude_token, "create", lambda: TOKEN)
    answers[0].extend(["", ""])
    fake = FakeDevice({"Home": "hunter2|é"})
    assert setup.run(Device(fake)) is True
    assert fake.saved == {"Home": "hunter2|é"} and fake.token == TOKEN
    out = capsys.readouterr().out
    assert "Home: connected" in out and "Claude token: works" in out
    assert "hunter2" not in out and TOKEN not in out


def test_running_again_keeps_a_working_token(monkeypatch, answers):
    known(monkeypatch, [Network("Home", "u1", current=True)], {"Home": "pw"})
    answers[0].append("1")
    fake = FakeDevice({"Home": "pw"})
    fake.token = TOKEN
    assert setup.run(Device(fake)) is True
    assert not any("claude_tok" in line for line in fake.written)


def test_device_ends_on_the_first_network_chosen(monkeypatch, answers):
    networks = [Network("Home", "u1", current=True), Network("Office", "u2")]
    known(monkeypatch, networks, {"Home": "a", "Office": "b"})
    fake = FakeDevice({"Home": "a", "Office": "b"})
    setup.set_up_networks(Device(fake), networks)
    assert fake.wifi == ("connected", "Home")


def test_wrong_password_is_asked_for_again(monkeypatch, answers):
    known(monkeypatch, [], {})
    answers[0].extend(["wrong one", "right one"])
    fake = FakeDevice({"Cafe": "right one"})
    setup.set_up_networks(Device(fake), [Network("Cafe")])
    assert fake.wifi == ("connected", "Cafe")


def test_network_out_of_range_stays_saved(monkeypatch, answers, capsys):
    known(monkeypatch, [], {"Office": "b"})
    fake = FakeDevice()
    setup.set_up_networks(Device(fake), [Network("Office", "u")])
    assert fake.saved == {"Office": "b"}
    assert "2.4 GHz" in capsys.readouterr().out


def test_rejected_token_is_replaced(monkeypatch, answers):
    monkeypatch.setattr(claude_token, "can_create", lambda: False)
    answers[0].append(TOKEN)
    fake = FakeDevice()
    fake.wifi = ("connected", "Home")
    fake.token = "expired"
    assert setup.set_up_token(Device(fake)) is True
    assert fake.token == TOKEN


def test_token_is_kept_unchecked_while_offline(answers, capsys):
    fake = FakeDevice()
    fake.token = "something"
    assert setup.set_up_token(Device(fake)) is True
    assert "CFG:token_test" not in fake.written
    assert "not checked" in capsys.readouterr().out


def test_skipping_the_token_leaves_setup_incomplete(monkeypatch, answers):
    monkeypatch.setattr(claude_token, "can_create", lambda: False)
    answers[0].append("")
    assert setup.set_up_token(Device(FakeDevice())) is False


def test_full_device_says_how_to_make_room():
    fake = FakeDevice()
    fake.saved = {str(i): "" for i in range(8)}
    with pytest.raises(SetupError, match="hold a network to forget"):
        Device(fake).add_network("one more", "")


def test_answers_that_the_log_ran_into_or_that_got_lost(monkeypatch):
    class Noisy(FakeDevice):
        """Loses the first answer to everything, and garbles the start of the second."""

        def write(self, data):
            super().write(data)
            tries = self.written.count(self.written[-1])
            answer = self.replies.pop()
            self.replies = ["I (5) wifi: CFG\n" if tries == 1 else f"I (6) wi {answer}"]

    monkeypatch.setattr(setup, "REPLY_TIMEOUT", 0.02)
    fake = Noisy()
    fake.wifi = ("joining", "Home")
    device = Device(fake)
    assert device.status().ssid == "Home"
    assert device.send("token_test") is True
    assert device.send("nonsense") is False


def test_a_silent_device_is_given_up_on(monkeypatch):
    monkeypatch.setattr(setup, "REPLY_TIMEOUT", 0.01)
    fake = FakeDevice()
    fake.write = lambda data: fake.written.append(data)
    with pytest.raises(SetupError, match="no answer"):
        Device(fake).status()
    assert len(fake.written) == setup.REPLY_TRIES


def test_a_late_answer_is_not_taken_for_the_next_one(monkeypatch):
    fake = FakeDevice()
    monkeypatch.setattr(fake, "reset_input_buffer", lambda: None)  # it comes after that, even
    fake.replies.append("CFG:OK|wifi_add\n")
    monkeypatch.setattr(fake, "handle", lambda key, *values: False)
    assert Device(fake).send("wifi_join", "00") is False


def test_older_firmware_does_not_name_the_command(monkeypatch):
    fake = FakeDevice()
    monkeypatch.setattr(fake, "write", lambda data: fake.replies.append("CFG:OK\n"))
    assert Device(fake).send("token_test") is True


@pytest.mark.parametrize("bad", ["short", "x" * 64, "é" * 32 + "x"])
def test_passwords_that_wifi_cannot_have_are_asked_for_again(answers, bad):
    queue, prompts = answers
    queue.extend([bad, "long enough"])
    fake = FakeDevice({"Home": "long enough"})
    setup.set_up_networks(Device(fake), [Network("Home")])
    assert fake.saved == {"Home": "long enough"}
    assert len(prompts) == 2 and bad not in "".join(prompts)


@pytest.mark.parametrize("good", ["", "12345678", "x" * 63, "aB" * 32])
def test_passwords_that_wifi_can_have(answers, good):
    answers[0].append(good)
    assert setup.ask_password("?") == good


def test_values_too_long_for_wifi_are_refused():
    device = Device(FakeDevice())
    device.add_network("x" * 32, "y" * 64)
    with pytest.raises(SetupError, match="too long"):  # bytes count, not characters
        device.add_network("é" * 17, "")
    with pytest.raises(SetupError, match="too long"):
        device.add_network("x", "y" * 65)


def test_line_break_in_a_value_is_refused():
    with pytest.raises(SetupError, match="line break"):
        Device(FakeDevice()).send("claude_tok", "a\nCFG:token_test")


def test_longest_line_fits_the_device():
    fake = FakeDevice()
    Device(fake).add_network("x" * 32, "y" * 64)
    Device(fake).send("claude_tok", "z" * setup.MAX_TOKEN)
    assert max(map(len, fake.written)) < 256  # LINE_BYTES in serial_link.c


def test_older_firmware_is_named():
    class Old(FakeDevice):
        def write(self, data):
            self.replies.append("CFG:ERR\n")

    with pytest.raises(SetupError, match="older firmware"):
        Device(Old()).status()


def test_garbled_status_is_asked_for_again():
    fake = FakeDevice()
    fake.replies.append("CFG:STATUS|connected|zz|none||ok\n")
    assert Device(fake).status().wifi == "off"


def test_silent_device_gives_up(monkeypatch):
    class Silent(FakeDevice):
        def write(self, data):
            pass

    monkeypatch.setattr(setup, "READY_TIMEOUT", 0.05)
    monkeypatch.setattr(setup, "REPLY_TIMEOUT", 0.05)
    with pytest.raises(SetupError, match="not answering"):
        Device(Silent()).wait_ready()
    with pytest.raises(SetupError, match="no answer"):
        Device(Silent()).send("token_test")


@pytest.mark.parametrize(
    "answer, chosen",
    [("1", [0]), ("3, 1", [2, 0]), ("2 2", [1]), ("all", [0, 1, 2])]
    + [(bad, None) for bad in ("0", "4", "x", ",")],
)
def test_choice(answer, chosen):
    assert setup.parse_choice(answer, 3) == chosen


def test_no_more_networks_than_the_device_holds():
    assert setup.parse_choice("all", 9) is None


# ---- The token in the output of `claude setup-token` ----


def test_token_found_between_colours():
    assert (
        claude_token.find_token(f"Your token:\r\n\x1b[33m{TOKEN}\x1b[39m\r\n\r\nStore it") == TOKEN
    )


def test_wrapped_token_is_joined():
    wrapped = f"  {TOKEN[:70]}\r\n  {TOKEN[70:]}\r\n\r\n  Store this token securely.\r\n"
    assert claude_token.find_token(wrapped) == TOKEN


@pytest.mark.parametrize("indent", ["", "  "])
def test_a_token_wrapped_at_any_width_is_whole(indent):
    assert len(TOKEN) == claude_token.FULL_LENGTH
    for width in range(40, 130):
        room = width - len(indent)
        lines = [indent + TOKEN[i : i + room] for i in range(0, len(TOKEN), room)]
        output = "\r\n".join(["Your token:", "", *lines, "", "Store this token securely."])
        assert claude_token.find_token(output) == TOKEN, width


def test_words_after_the_token_are_not_taken():
    assert claude_token.find_token(f"{TOKEN}\nStore\n") == TOKEN
    assert claude_token.find_token(f"{TOKEN}\x1b[1Cis yours") == TOKEN


def test_no_token():
    assert claude_token.find_token("Login cancelled") is None
    assert claude_token.find_token("starts with sk-ant-oat01-...") is None


# ---- NetworkManager ----


def test_saved_networks(monkeypatch):
    connections = {
        "u-old": ("Office: 2nd", "wpa-psk", "infrastructure"),
        "u-now": ("Home", "sae", "infrastructure"),
        "u-dup": ("Home", "wpa-psk", "infrastructure"),
        "u-corp": ("Corp", "wpa-eap", "infrastructure"),
        "u-ap": ("Hotspot", "wpa-psk", "ap"),
        "u-open": ("Cafe", "", "infrastructure"),
    }
    listing = [
        "u-old:802-11-wireless:no:500",
        "u-now:802-11-wireless:yes:100",
        "u-dup:802-11-wireless:no:400",
        "u-corp:802-11-wireless:no:900",
        "u-ap:802-11-wireless:no:800",
        "u-open:802-11-wireless:no:0",
        "u-eth:802-3-ethernet:yes:999",
    ]
    calls = []

    def nmcli(*args):
        calls.append(args)
        if args[-2:] == ("connection", "show"):
            return listing
        field = args[args.index("-g") + 1].split(".")[1]
        ssid, security, mode = connections[args[-1]]
        return [{"ssid": ssid, "key-mgmt": security, "mode": mode, "psk": "pw"}[field]]

    monkeypatch.setattr(wifi_networks, "_nmcli", nmcli)
    found = wifi_networks.saved_networks()
    assert [(n.ssid, n.secured, n.current) for n in found] == [
        ("Home", True, True),
        ("Office: 2nd", True, False),
        ("Cafe", False, False),
    ]
    assert not any("-s" in call for call in calls)  # no password is read just to list them
    assert wifi_networks.saved_password(found[0]) == "pw"
    assert wifi_networks.saved_password(found[2]) == ""
