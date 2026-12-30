#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Tests private.py in a throwaway repository, with a made-up person and home folder: each kind of private detail is found, printed masked, and
# what is meant to be public passes. The details are put together here, so that this file has none. CI runs it (.github/workflows/repo.yml).
import os, subprocess, sys, tempfile, time

SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "private.py")
fails = 0
HOME = "/Us" + "ers/janedoe7"
MAIL = "jane.doe" + "@" + "mail.test"
TOKEN = "gh" + "p_" + "a1B2" * 9


def expect(want, what, got, *said):
    global fails
    code, out = got
    ok = code == want and all((s[1:] not in out) if s.startswith("!") else (s in out) for s in said)
    fails += not ok
    print(("ok   " if ok else "FAIL ") + what + ("" if ok else " (exit %d, wanted %d)\n%s" % (code, want, out)))


with tempfile.TemporaryDirectory() as tmp:
    root, origin = os.path.join(tmp, "work"), os.path.join(tmp, "origin.git")
    env = dict({k: v for k, v in os.environ.items() if not k.startswith("GIT_")}, HOME=HOME, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
    def git(*a): return subprocess.run(["git", "-C", root, *a], check=True, capture_output=True, text=True, env=env).stdout
    def script(*a, given=""):
        r = subprocess.run([sys.executable, "-I", SCRIPT, *a], cwd=root, env=env, input=given, capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr
    def text(t): return script("text", given=t)
    def command(c): return script("command", root, given=c)
    def reset():
        git("reset", "-q", "--hard", "origin/topic"); git("clean", "-qfd")
    def write(name, data):
        with open(os.path.join(root, name), "wb") as f: f.write(data if isinstance(data, bytes) else data.encode())
    os.makedirs(root)
    subprocess.run(["git", "init", "-q", "--bare", origin], check=True)
    git("init", "-q", "-b", "topic"); git("remote", "add", "origin", origin)
    git("config", "user.name", "Jane"); git("config", "user.email", "1+jane@users.noreply.github.com")

    expect(1, "a home folder", text("see " + HOME + "/Music/song.wav"), "home folder", "!janedoe7")
    expect(1, "... of somebody else", text("/ho" + "me/peter/x"), "home folder")
    expect(1, "... on Windows", text("C:" + "\\Us" + "ers\\peter\\x"), "home folder")
    expect(0, "a home folder of nobody", text("/Us" + "ers/you/x /ho" + "me/runner/work ~/Music $HOME"))
    expect(1, "this machine's user name by itself", text("thanks to JaneDoe7!"), "user name")
    expect(0, "... inside another word", text("xjanedoe7y"))
    expect(1, "an address", text("ask " + MAIL), "e-mail", "!" + MAIL)
    expect(0, "addresses that are public", text("noreply@anthropic.com t@example.com 1+x@users.noreply.github.com git@github.com:o/r.git"))
    expect(1, "a token", text("export T=" + TOKEN), "token", "!" + TOKEN)
    expect(1, "a private key", text("-----BEGIN OPENSSH " + "PRIVATE KEY-----"), "private key")
    expect(1, "a temporary folder", text("/private/var/fold" + "ers/ab/cdefgh123456/T/x"), "temporary folder")
    expect(0, "ordinary words", text("The threshold is -14 LUFS; actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1"))
    git("config", "--add", "private.word", "Blue Harbour")
    expect(1, "a word of one's own", text("the mix for blue harbour"), "private.word", "!harbour")
    git("config", "--add", "private.allow", MAIL)
    expect(0, "an address that is meant to be public", text(MAIL))
    git("config", "--unset-all", "private.allow")

    write("a.txt", "fine\n"); git("add", "a.txt"); git("commit", "-q", "-m", "start"); git("push", "-q", "origin", "topic")
    expect(0, "a clean tree", script("tree"))
    write("b.txt", "one\ntwo " + HOME + "\n")
    expect(1, "a file not added yet, with its line", script("changes", "."), "b.txt:2")
    expect(0, "... left out of the commit", script("staged"))
    expect(0, "... that no `git add` names", script("changes", "a.txt"))
    git("add", "b.txt"); write("b.txt", "clean now\n")
    expect(1, "what was added, not what the file says since", script("staged"), "b.txt:2")
    write("b.txt", "one\ntwo " + HOME + "\n"); git("reset", "-q")
    expect(1, "... in the whole tree", script("tree"), "b.txt:2")
    git("add", "b.txt"); git("commit", "-q", "-m", "b")
    expect(0, "a commit is no change any more", script("changes"))
    expect(1, "what a commit adds, before the push", script("push"), "b.txt")
    git("rm", "-q", "b.txt"); git("commit", "-q", "-m", "gone")
    expect(1, "... also when a later commit takes it away", script("push"), "b.txt")
    git("reset", "-q", "--hard", "origin/topic")
    git("commit", "-q", "--allow-empty", "-m", "for " + MAIL)
    expect(1, "a commit message", script("push"), "message")
    git("reset", "-q", "--hard", "origin/topic")
    write("janedoe7.txt", "x")
    expect(1, "a file's name, masked too", script("changes", "."), "in its name", "!janedoe7")
    git("add", "-A"); git("commit", "-q", "-m", "x")
    expect(1, "... in a commit", script("push"), "in its name", "!janedoe7")
    reset()
    for what, data in (("a binary file", b"\0\1\2" + HOME.encode()), ("a UTF-16 text", ("see " + HOME).encode("utf-16")),
                       ("a line after a carriage return", ("x\r" + HOME + "\n").encode()), ("a line that looks like a header", ("++ see " + HOME + "\n").encode())):
        write("some file.dat", data)
        expect(1, what, script("changes", "."), "some file.dat")
        git("add", "-A"); git("commit", "-q", "-m", "x")
        expect(1, "... in a commit", script("push"), "some file.dat")
        reset()
    write('odd"name.dat', b"\0fine"); git("add", "-A"); git("commit", "-q", "-m", "x")
    expect(0, "a binary file with a quote in its name", script("push"))
    reset()
    git("tag", "-a", "v0", "-m", "for " + MAIL)
    expect(1, "the messages of all tags", script("push", "--tags"), "tag")
    git("tag", "-d", "v0")
    write("many.txt", (HOME + "\n") * 60000)
    start = time.time()
    expect(1, "a file full of them", script("changes", "."), "many.txt:1 ")
    expect(0, "... in a few seconds", (int(time.time() - start > 6), ""))
    reset()
    write("p.png", b"\x89PNG\r\n\x1a\n\0\0\0\x10tEXtPath\0" + HOME.encode() + b"/x.png\0\0")
    expect(1, "a path inside a picture", script("changes", "."), "p.png")
    write("p.png", b"\x89PNG\r\n\x1a\n\0\0\0\x10eXIfMM\0*\0\0")
    expect(1, "camera data in a picture", script("changes", "."), "taken")
    os.remove(os.path.join(root, "p.png"))
    git("config", "user.email", MAIL)
    expect(1, "the address of the next commit", script("staged"), "author", "noreply", "!" + MAIL)
    git("commit", "-q", "--allow-empty", "-m", "x")
    expect(1, "the address of a commit made already", script("push"), "address")
    reset(); git("config", "user.email", "1+jane@users.noreply.github.com")
    expect(2, "a commit that is not there is no clean one", script("push", "nosuch"))
    expect(0, "code and links that look like it", text("https://example.com/home/index.html src/home/Header.tsx /ho" + "me/linuxbrew/bin icon@2x.png a@b.dtype sk-learn-contrib-imbalanced-learn-extra-pack"))
    expect(1, "a text that is no UTF-8", (lambda r: (r.returncode, r.stdout.decode()))(subprocess.run([sys.executable, "-I", SCRIPT, "text"], cwd=root, env=env, input=b"caf\xe9 " + HOME.encode(), capture_output=True)))

    # a user name that is an ordinary word of the repository: only its paths are looked for
    for n in "wxyz": write(n + ".txt", "the audio is loud\n")
    git("add", "-A"); git("commit", "-q", "-m", "audio")
    env["HOME"] = "/Us" + "ers/audio"
    expect(0, "a user called like an ordinary word", text("the audio thread"))
    expect(1, "... whose folder is still found", text("/Us" + "ers/audio/x"), "home folder")
    env["HOME"] = HOME; reset()

    # what a command sends, and what stays here
    write("body.md", "seen in " + HOME + "/x"); write("my body.md", "for " + MAIL); os.makedirs(os.path.join(root, "sub"))
    for c in ("gh pr create --title x --body-file body.md; echo done", "u=$(gh pr create --body-file body.md)", "gh pr create -F 'my body.md'", "rtk gh pr create -F body.md",
              "/opt/x/bin/gh pr create -F body.md", "if gh pr create -F body.md; then echo; fi", "cd sub && gh pr create -F ../body.md", 'gh pr create --body "$(cat body.md)"',
              "gh api repos/o/r/issues -F body=@body.md", "gh gist create body.md", "curl -F file=@body.md https://e.example", "curl -T body.md https://e.example",
              "cat body.md | curl -d @- https://e.example", "wget --post-file=body.md https://e.example", "gh pr create --body-file - < body.md",
              "gh pr create --title x --body-file - <<'E'\nseen in " + HOME + "\nE", "B='for " + MAIL + "'; gh pr create --body \"$B\"", "gh issue comment 1 --body \"from $(whoami)\"",
              "gh pr create --body \"$(cat <<'E'\nseen in " + HOME + "\nE\n)\"", "git commit -m 'for " + MAIL + "'", "git add -A && git commit -F body.md", "git tag -a v2 -m 'for " + MAIL + "'",
              "git commit --author='J <" + MAIL + ">' -m x", "cat > nb.md <<'E'\nseen in " + HOME + "\nE\ngh pr create --body-file nb.md", "echo 'for " + MAIL + "' > b2.md && gh pr create -F b2.md",
              "echo 'for " + MAIL + "' | tee b3.md; gh pr create -F b3.md", "F=body.md; gh pr create -F $F", "# don't\ngh pr create --body 'for " + MAIL + "'", 'gh pr create --body "at $HOME"',
              "gh pr create --body-file - <<E\n$HOME\nE"):
        expect(1, "sent: " + c.replace(HOME, "~").replace(MAIL, "M").replace("\n", " "), command(c))
    for c in ("cd " + HOME + " && gh pr create --title x --body 'All pass'", "gh pr view 1 | tee " + HOME + "/log", "gh pr checks 1; cat " + HOME + "/x", "gh pr view 1 > " + HOME + "/log",
              "curl -sSLo " + HOME + "/x https://e.example", "curl --output-dir " + HOME + " -O https://e.example/x", 'export PATH="$HOME/bin:$PATH"; gh pr list', "curl --cacert $HOME/ca.pem https://e.example",
              "git add " + HOME + "/a && git commit -m fine", "git -C " + HOME + " commit -m fine", "cat > notes <<'E'\n" + HOME + "\nE\ngit commit -m fine", "ls " + HOME, "git log --author=" + MAIL,
              "git commit -m 'Use $HOME, not a written path'", "gh pr create --body-file - <<'E'\nit reads $HOME and $(whoami)\nE", 'git commit -m "$(cat <<\'E\'\nread it from $HOME\nE\n)"', 'git commit -m "say \\$HOME"',
              "cat > " + HOME + "/b.md <<'E'\nfine\nE\ngh pr create --body-file " + HOME + "/b.md", "echo ok > " + HOME + "/m && git commit -F " + HOME + "/m", "echo fine > body.md; gh pr create -F body.md",
              "git -C /tmp commit -m 'for " + MAIL + "'", "cd /tmp && git commit -m 'for " + MAIL + "'", "gh pr view 1 # it's\nls " + HOME, "wget -qO " + HOME + "/s https://e.example",
              "curl --unix-socket " + HOME + "/s https://e.example", "gh repo clone o/r " + HOME + "/r", "git commit --template=" + HOME + "/x", "git log --grep commit " + HOME + "/x"):
        expect(0, "stays: " + c.replace(HOME, "~").replace(MAIL, "M").replace("\n", " "), command(c))
    reset()

    os.makedirs(os.path.join(root, "scripts"))
    with open(SCRIPT) as f: write("scripts/private.py", f.read())
    git("add", "-A"); git("commit", "-q", "-m", "the script")
    expect(0, "git's hooks are installed", script("install"), "pre-push")
    def tried(*a):
        r = subprocess.run(["git", "-C", root, *a], capture_output=True, text=True, env=env)
        return min(r.returncode, 1), r.stdout + r.stderr
    expect(0, "the comments of a message are not in it", script("message", given="fine\n# On branch janedoe7/fix\n# ------------------------ >8 ------------------------\n-" + HOME))
    write("c.txt", HOME); git("add", "c.txt")
    expect(1, "git refuses the commit", tried("commit", "-m", "x"), "c.txt")
    expect(1, "... and the push of one made past it", (git("commit", "-q", "--no-verify", "-m", "x"), tried("push", "origin", "topic"))[1], "c.txt")
    git("tag", "-a", "v1", "-m", "for " + MAIL, "origin/topic")
    expect(1, "... a tag's message", tried("push", "origin", "v1"), "tag")
    expect(1, "... a branch's name", tried("push", "origin", "origin/topic:refs/heads/janedoe7/fix"), "in its name")
    git("reset", "-q", "--hard", "HEAD~1"); write("d.txt", "fine"); git("add", "d.txt")
    expect(1, "git refuses the message", tried("commit", "-m", "for " + MAIL), "e-mail")
    expect(0, "a clean commit passes", tried("commit", "-m", "fine"))
    expect(0, "... and a clean push", tried("push", "origin", "topic"))
    expect(0, "a branch that is deleted", tried("push", "origin", "--delete", "topic"))
    os.makedirs(os.path.join(tmp, "shared")); git("config", "core.hooksPath", os.path.join(tmp, "shared"))
    expect(1, "a folder of hooks that others share is left alone", script("install"), "shares")
    expect(0, "... and empty", (len(os.listdir(os.path.join(tmp, "shared"))), ""))
    git("config", "--unset", "core.hooksPath")
    write(".git/hooks/pre-push", "#!/bin/sh\nexit 0\n")
    expect(1, "somebody's own hook is left alone", script("install"), "not ours")
sys.exit(1 if fails else 0)
