"""python3 -m unittest test_server   (no server or packages needed)"""
import importlib, os, subprocess, sys, tempfile, unittest

HERE = os.path.dirname(os.path.abspath(__file__))


def run(scene, edit=None, **env):
    d = tempfile.mkdtemp()
    subprocess.run([sys.executable, f"{HERE}/make_sample.py", d, scene], check=True)
    if edit:
        edit(d)
    os.environ.update(EMHTTP_DIR=f"{d}/emhttp", NOTIFY_DIR=f"{d}/notifications", SHARE_DIR=f"{d}/run", IGNORE=env.get("IGNORE", ""))
    import server
    importlib.reload(server)
    return server.status()


def sub(path, a, b, count=1):
    def f(d):
        s = open(f"{d}/{path}").read()
        assert a in s
        open(f"{d}/{path}", "w").write(s.replace(a, b, count))
    return f


class T(unittest.TestCase):
    def texts(self, s):
        return [i["t"] for i in s["issues"]]

    def test_healthy(self):
        s = run("healthy")
        self.assertEqual((s["lvl"], s["issues"]), (0, []))
        self.assertEqual([d["s"] for d in s["drv"]], ["P1", "P2", "1", "2", "3", "4", "Cache"])
        self.assertEqual((s["arr"]["tb"], s["arr"]["fr"]), (24.0, 7.0))
        self.assertEqual((s["ct"]["run"], s["ct"]["all"]), (24, 25))

    def test_problem_order_and_text(self):
        s = run("problem")
        t = self.texts(s)
        self.assertEqual(s["lvl"], 2)
        self.assertEqual(t[0], "Parity 2 is disabled")
        for want in ("Disk 2 is hot, 47\u00b0C", "radarr stopped with an error", "cameras is unhealthy", "1 unread alert in Unraid"):
            self.assertIn(want, t)

    def test_ignore(self):
        s = run("problem", IGNORE="Parity 2, radarr")
        self.assertNotIn("Parity 2 is disabled", self.texts(s))
        self.assertNotIn("radarr stopped with an error", self.texts(s))

    def test_check_progress(self):
        c = run("check")["arr"]["chk"]
        self.assertEqual((c["n"], c["p"], c["pause"]), ("Parity check", 42.5, 0))
        self.assertAlmostEqual(c["eta"] / 3600, 7.9, delta=0.1)

    def test_paused_check(self):
        s = run("check", sub("emhttp/var.ini", 'mdResyncDt="30"', 'mdResyncDt="0"'))
        self.assertEqual((s["arr"]["chk"]["pause"], s["arr"]["chk"]["eta"]), (1, -1))

    def test_stopped(self):
        self.assertEqual(self.texts(run("stopped"))[0], "Array is stopped")

    def test_smart_and_acknowledged(self):
        line = "\n" * 7 + "197 Current_Pending_Sector 0x0012 100 100 000 Old_age Always - 24\n"
        w = lambda d: open(f"{d}/emhttp/smart/parity2", "w").write(line)
        self.assertIn("Parity 2 has 24 pending sectors", self.texts(run("healthy", w)))

        def acked(d):
            w(d)
            open(f"{d}/emhttp/monitor.ini", "w").write('[smart]\nparity2.197="24"\nparity2.ack="true"\n')
        self.assertEqual(self.texts(run("healthy", acked)), [])

    def test_removed_parity(self):
        s = run("healthy", lambda d: open(f"{d}/emhttp/disks.ini", "a").write('["parity2"]\nstatus="DISK_NP_DSBL"\ncolor="grey-off"\ntemp="*"\n'))
        self.assertEqual(self.texts(s), ["Parity 2 is missing or removed"])

    def test_missing_files(self):
        s = run("healthy", lambda d: os.remove(f"{d}/emhttp/disks.ini"))
        self.assertEqual(self.texts(s)[0], "Can't read Unraid's status files")

    def test_stale_or_absent_docker_data(self):
        self.assertIsNone(run("healthy", lambda d: os.utime(f"{d}/run/containers.json", (1, 1)))["ct"])
        self.assertIsNone(run("healthy", lambda d: os.remove(f"{d}/run/containers.json"))["ct"])

    def test_old_stop_is_not_a_crash(self):
        s = run("healthy", sub("run/containers.json", "Exited (0) 2 weeks", "Exited (1) 2 weeks"))
        self.assertEqual(s["lvl"], 0)

    def test_text_is_drawable(self):
        import server
        self.assertEqual(server.clean("45&#8201;&#176;C<br>caf\u00e9 \U0001f600 <b>x</b>"), "45 \u00b0C, caf\u00e9 x")


if __name__ == "__main__":
    unittest.main()
