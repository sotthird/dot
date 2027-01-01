"""``dot-host install`` writes a systemd user unit."""

import pytest

from dot_host import install


@pytest.fixture
def system(tmp_path, monkeypatch):
    calls = []
    monkeypatch.setenv("XDG_CONFIG_HOME", str(tmp_path))
    monkeypatch.setattr(install.shutil, "which", lambda name: f"/bin/{name}")
    monkeypatch.setattr(install, "systemctl", lambda *args: calls.append(args[0]))
    monkeypatch.setattr(install, "device_ports", lambda: [])
    return calls


def test_install_and_remove(system, monkeypatch):
    monkeypatch.setenv("PATH", "/odd 100%/bin")
    install.main([])
    text = install.unit_path().read_text()
    assert '"-m" "dot_host" "usage"\n' in text
    assert 'Environment="PATH=/odd 100%%/bin"' in text
    assert system == ["daemon-reload", "enable", "restart"]

    install.main(["--remove"])
    assert not install.unit_path().exists()
    assert system[3:] == ["disable", "daemon-reload"]
    with pytest.raises(SystemExit):
        install.main(["--remove"])


def test_the_apps_and_port_are_kept(system):
    install.main(["ci", "cpu", "--port", "/dev/x$1"])
    assert '"ci" "cpu" "--port" "/dev/x$$1"' in install.unit_path().read_text()


def test_ci_keeps_the_repository(system, tmp_path, monkeypatch):
    monkeypatch.delenv("CI_REPO_DIR", raising=False)
    monkeypatch.chdir(tmp_path)
    install.main(["ci"])
    assert f'"--repo" "{tmp_path}"' in install.unit_path().read_text()
    monkeypatch.setenv("CI_REPO_DIR", "app")
    install.main(["usage", "ci"])
    assert f'"--repo" "{tmp_path / "app"}"' in install.unit_path().read_text()
    install.main(["ci", "--repo", "/elsewhere"])
    assert '"--repo" "/elsewhere"' in install.unit_path().read_text()
    install.main([])
    assert "--repo" not in install.unit_path().read_text()


def test_the_port_is_named_by_serial_number(tmp_path, monkeypatch):
    port = tmp_path / "ttyACM0"
    port.touch()
    by_id = tmp_path / "by-id"
    by_id.mkdir()
    (by_id / "usb-dot").symlink_to(port)
    monkeypatch.setattr(install, "BY_ID", by_id)
    assert install.stable_name(str(port)) == str(by_id / "usb-dot")
    assert install.stable_name("/dev/other") == "/dev/other"


def test_without_systemd(monkeypatch):
    monkeypatch.setattr(install.shutil, "which", lambda name: None)
    with pytest.raises(SystemExit, match="systemd"):
        install.main([])


def test_an_unknown_app_is_refused(system):
    with pytest.raises(SystemExit):
        install.main(["nope"])
    assert system == []
