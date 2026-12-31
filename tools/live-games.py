r"""live-games.py <game> <folder of the game> <work folder> [guests] [seconds]
A real game hosts on this PC, TwoFly's own code (build\tests\twofly-tests.exe, "live: a real game through the party") shows it to a party and
opens the tunnel, and the same game joins through it. Every program gets a desktop that nobody sees, a profile of its own in the work folder,
no sound and no updates; at the end all of them are stopped. The words after the switches for tests are those of TwoFly (tests\test-hosted.cpp).
<game>: halflife, ut2004 (the one-file build). Guest "0": no client, only the server."""
import ctypes as C, os, subprocess, sys, time
from ctypes import wintypes as W

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
game, folder, work = sys.argv[1], os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
guests = int(sys.argv[4]) if len(sys.argv) > 4 else 1
seconds = float(sys.argv[5]) if len(sys.argv) > 5 else 90
u, k = C.WinDLL("user32", use_last_error=True), C.WinDLL("kernel32", use_last_error=True)


class SI(C.Structure):
    _fields_ = [("cb", W.DWORD), ("r", W.LPWSTR), ("desk", W.LPWSTR), ("title", W.LPWSTR)] + [(n, W.DWORD) for n in ("x", "y", "w", "h", "cx", "cy", "fill", "flags")] + \
               [("show", W.WORD), ("n2", W.WORD), ("r2", C.c_void_p), ("i", W.HANDLE), ("o", W.HANDLE), ("e", W.HANDLE)]


class PI(C.Structure):
    _fields_ = [("p", W.HANDLE), ("t", W.HANDLE), ("pid", W.DWORD), ("tid", W.DWORD)]


class LIMITS(C.Structure):
    _fields_ = [("a", C.c_int64 * 2), ("flags", W.DWORD), ("rest", C.c_byte * 200)]


u.CreateDesktopW.restype = k.CreateJobObjectW.restype = W.HANDLE
u.CreateDesktopW.argtypes = [W.LPCWSTR, C.c_void_p, C.c_void_p, W.DWORD, W.DWORD, C.c_void_p]
k.CreateJobObjectW.argtypes = [C.c_void_p, W.LPCWSTR]
k.SetInformationJobObject.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.DWORD]
k.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
k.TerminateJobObject.argtypes = [W.HANDLE, W.UINT]
k.ResumeThread.argtypes = [W.HANDLE]
k.WaitForSingleObject.argtypes = [W.HANDLE, W.DWORD]
k.CreateProcessW.argtypes = [W.LPCWSTR, W.LPWSTR, C.c_void_p, C.c_void_p, W.BOOL, W.DWORD, C.c_void_p, W.LPCWSTR, C.c_void_p, C.c_void_p]
job = k.CreateJobObjectW(None, None)
size = 144 if C.sizeof(C.c_void_p) == 8 else 112
limits = LIMITS(); limits.flags = 0x2000  # everything of this job ends with this program
if not k.SetInformationJobObject(job, 9, C.byref(limits), size): sys.exit("no job: %d" % C.get_last_error())


def start(name, exe, words, env):
    desk = "pg-%d-%s" % (os.getpid(), name)
    if not u.CreateDesktopW(desk, None, None, 0, 0x10000000, None): sys.exit("no desktop: %d" % C.get_last_error())
    si, pi = SI(), PI()
    si.cb, si.desk = C.sizeof(si), "WinSta0\\" + desk
    block = "\0".join("%s=%s" % x for x in sorted({**os.environ, **env}.items(), key=lambda x: x[0].upper())) + "\0\0"
    block = C.create_unicode_buffer(block)
    line = C.create_unicode_buffer('"%s" %s' % (exe, words))
    if not k.CreateProcessW(exe, line, None, None, False, 0x08000404, block, os.path.dirname(exe), C.byref(si), C.byref(pi)): sys.exit("%s does not start: %d" % (exe, C.get_last_error()))
    if not k.AssignProcessToJobObject(job, pi.p):
        k.TerminateProcess.argtypes = [W.HANDLE, W.UINT]
        k.TerminateProcess(pi.p, 1)
        sys.exit("cannot contain game")
    k.ResumeThread(pi.t)
    print(time.strftime("%H:%M:%S"), name, words, flush=True)
    return pi


def lab(name):
    """The profile of one player: the folders that Windows and the games look in."""
    home = os.path.join(work, name)
    for d in ("Documents\\My Games", "AppData\\Local", "AppData\\Roaming", "temp"): os.makedirs(os.path.join(home, d), exist_ok=True)
    return home, {"USERPROFILE": home, "LOCALAPPDATA": home + "\\AppData\\Local", "APPDATA": home + "\\AppData\\Roaming", "TEMP": home + "\\temp", "TMP": home + "\\temp"}


def play(name, words, number):
    home, env = lab(name)
    exe = {"halflife": "Half-Life.exe", "ut2004": "Unreal Tournament 2004.exe"}[game]
    if game == "halflife":
        test = "--test --windowed --width 640 --height 480 --mute --no-input-capture --no-update --profile p%d " % number
        words = words + " -condebug"
    elif game == "ut2004":
        test = '--test --no-update --state-dir "%s\\state" ' % home
        words += " -forcelogflush"
    return start(name, os.path.join(folder, exe), test + words, env)


host = {"halflife": '-- +hostname "Test game" +maxplayers 12 +map crossfire',
        "ut2004": "--no-steam -- DM-Rankin?Game=XGame.xDeathMatch?MaxPlayers=8?Listen"}[game]
join = {"halflife": "-- +connect %s", "ut2004": "--no-steam -- %s"}[game]
out = os.path.join(work, "out")
os.makedirs(out, exist_ok=True)
if os.listdir(out): sys.exit("use a fresh work folder")
code = 1
try:
    server = play("host", host, 1)
    env = dict(os.environ, TWOFLY_TESTMODE="1", TWOFLY_NOUPDATE="1", TFT_REQUIRE_PLAYERS="1" if guests else "0", TFT_LIVE_GAME=game, TFT_LIVE_OUT=out, TFT_LIVE_GUESTS=str(max(guests, 1)))
    test = subprocess.Popen([ROOT + r"\build\tests\twofly-tests.exe", "--tools", ROOT + r"\tools", "--verbose", "--only", "a real game through the party"], env=env, cwd=ROOT, creationflags=0x08000000, stdout=sys.stdout, stderr=sys.stdout)
    addresses = [os.path.join(out, "address%d.txt" % n) for n in range(1, max(guests, 1) + 1)]
    while test.poll() is None and not all(os.path.exists(a) for a in addresses): time.sleep(.5)
    if test.poll() is None:
        time.sleep(1)
        for n, a in enumerate(addresses[:guests], 1):
            play("guest%d" % n, join.replace("{n}", str(n)) % open(a).read().strip(), n + 1)
        end = time.time() + seconds
        while time.time() < end and test.poll() is None: time.sleep(.5)
        open(os.path.join(out, "stop"), "w").close()
    code = test.wait(60)
finally:
    k.TerminateJobObject(job, 1)
    if "test" in globals() and test.poll() is None:
        test.kill()
        test.wait()
print(time.strftime("%H:%M:%S"), "done", code)
sys.exit(code)
