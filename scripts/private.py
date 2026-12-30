#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# Finds what would give away the person or the machine this repository is worked on, before it is published. Used by the hooks of an agent
# (hooks/guard.py) and of git (`install`), by facts.sh repo and by CI.
#   scripts/private.py tree                every file git tracks, and every new one it does not ignore
#   scripts/private.py staged              what the next commit holds, and the address it would carry
#   scripts/private.py changes [<path>..]  the same for tracked files as they are now, and for the new files under the paths (a commit with `git add`)
#   scripts/private.py push [<rev> ...]    the commits and tags no remote has yet (HEAD's, or those given): addresses, messages, names, added lines
#   scripts/private.py files <path> ...    what is in these files, wherever they are
#   scripts/private.py text                what stands on standard input
#   scripts/private.py command <folder>    a shell command on standard input, run in that folder: what `gh`, `curl`, `wget` or a commit would send
#   scripts/private.py install             pre-commit, commit-msg and pre-push in this clone, for every tool and person that uses git here
# It looks for home folders, addresses, keys and tokens, camera data in pictures, and this machine's own names, which it asks the machine for
# each time: they are written nowhere, and what is found is printed masked. Exit 1: something was found. Exit 2: it could not look.
# For this clone alone (kept in .git/config, never committed):
#   git config --add private.word  "<a client, a band, a street>"     also looked for
#   git config --add private.allow "<a name or an address>"           meant to be public (the user's name, not the path of a folder)
# A seat belt, not a wall: it reads no text in a picture's pixels, no archive, no submodule, and no command inside a script or a quoted shell.
import codecs, getpass, os, re, shlex, socket, subprocess, sys

ANYONE = set("""admin administrator app build builder ci codespace docker ec2-user git home jovyan linuxbrew localhost mac macbook macbook-air
    macbook-pro me name node pi postgres root runner shared someone ubuntu user username vagrant vscode you your-name""".split()) | {
    "macbook air", "macbook pro", "mac mini", "mac studio", "imac"}
NOT_A_DOMAIN = "png|jpe?g|gif|svg|webp|pdf|wav|h|hpp|c|cpp|mm|py|js|ts|tsx|jsx|css|html|md|json|xml|ya?ml|txt|sh|dtype|shape"
PATTERNS = [
    ("a home folder", re.compile(r"(?:(?<![\w.-])/(?:Users|home)/|\b[A-Za-z]:\\{1,2}Users\\{1,2})([A-Za-z0-9][\w.-]*\w)")),
    ("a temporary folder of this machine", re.compile(r"/var/folders/\w\w/\w{8,}|/tmp/claude-\d+/")),
    ("an e-mail address", re.compile(r"(?<![\w.+-])([\w.+-]+@(?:[A-Za-z0-9-]+\.)+(?!(?:%s)\b)[A-Za-z]{2,})(?![\w-])" % NOT_A_DOMAIN)),
    ("a private key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY")),
    ("a token", re.compile(r"\b(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_\w{30,}|glpat-[\w-]{20,}|sk-(?=[\w-]*\d)[\w-]{32,}|[sr]k_live_\w{20,}|hf_[A-Za-z0-9]{30,}"
                          r"|AKIA[0-9A-Z]{16}|AIza[\w-]{35}|xox[abprs]-[\w-]{20,}|npm_[A-Za-z0-9]{36}|eyJ[\w-]{15,}\.eyJ[\w-]{15,}\.[\w-]{15,})")),
]
PUBLIC_ADDRESS = re.compile(r"^(?:[\w.-]+\.)?no-?reply@|@users\.noreply\.github\.com$|@(?:[\w-]+\.)*example\.(?:com|org|net)$|^git@", re.I)
MOST = 20   # findings told of one file


class CannotLook(Exception): pass


def run(*command):   # "" when there is no answer: only for what may be missing
    try: return subprocess.run(command, capture_output=True, timeout=20).stdout.decode("utf-8", "replace").strip()
    except (OSError, subprocess.SubprocessError): return ""


def git(*args, given=None):   # bytes; a git that fails must not read as "nothing found"
    r = subprocess.run(["git", "-c", "core.quotePath=false", "-c", "log.showRoot=true", *args], input=given, capture_output=True)
    if r.returncode: raise CannotLook("git %s: %s" % (args[0], r.stderr.decode("utf-8", "replace").strip()[:200]))
    return r.stdout


def names(*args): return [n for n in git(*args).decode("utf-8", "surrogateescape").split("\0") if n]


def mask(word): return word[:2] + "..." if len(word) > 4 else "..."


class Finder:
    def __init__(self):
        self.allowed = {w.lower() for w in run("git", "config", "--get-all", "private.allow").splitlines() if w}
        home, root = os.path.expanduser("~"), os.path.realpath(run("git", "rev-parse", "--show-toplevel") or ".")
        self.words = words = {}
        def add(kind, word, least=4, name=False):
            word = (word or "").strip()
            if len(word) < least or word.lower() in ANYONE | self.allowed | set(words): return
            # a name that is an ordinary word of this repository ("audio", "mark") is only looked for as part of a path
            if name and len(run("git", "grep", "-liwF", "-m1", "-e", word, "HEAD").splitlines()) > 3: return
            words[word.lower()] = kind
        users = {os.path.basename(home)}
        try: users.add(getpass.getuser())
        except (KeyError, OSError): pass
        for u in users: add("this machine's user name", u, name=True)
        try:
            import pwd
            full = pwd.getpwuid(os.getuid()).pw_gecos.split(",")[0]
            if " " in full.strip(): add("the name of this machine's user", full)   # one word alone is too often an ordinary one
        except (ImportError, KeyError): pass
        for h in [socket.gethostname()] + ([run("scutil", "--get", n) for n in ("ComputerName", "LocalHostName")] if sys.platform == "darwin" else []):
            for n in {h, h.split(".")[0]}: add("this machine's name", n, 6, name=True)
        mail = run("git", "config", "user.email")
        if not PUBLIC_ADDRESS.search(mail): add("git's e-mail address", mail)
        if not {u.lower() for u in users} & (self.allowed | ANYONE):
            add("the home folder of this machine", home if home.count("/") > 1 else "")
            disk = re.match(r"/(?:Volumes|mnt|media|run/media)/[^/]+", root)
            if disk or root.startswith(home + "/"): add("a folder of this machine", root)
            if disk: add("a disk of this machine", disk[0])
        for w in run("git", "config", "--get-all", "private.word").splitlines(): add("a word of private.word", w, 1)
        ends = lambda w: (r"(?<![^\W_])" if w[0].isalnum() else "") + re.escape(w) + (r"(?![^\W_])" if w[-1].isalnum() else "")
        self.own = re.compile("|".join(ends(w) for w in sorted(words, key=len, reverse=True)), re.I) if words else None

    def public(self, address): return bool(PUBLIC_ADDRESS.search(address)) or address.lower() in self.allowed

    def places(self, text):   # (start, end, kind, word)
        found = {}
        for kind, pattern in PATTERNS:
            for m in pattern.finditer(text):
                word = m[pattern.groups]
                if kind == "a home folder" and word.lower() in ANYONE | self.allowed: continue
                if kind == "an e-mail address" and self.public(word): continue
                found[m.start(pattern.groups)] = (m.end(pattern.groups), kind, word)
                if len(found) > 4 * MOST: break
        for i, m in enumerate(self.own.finditer(text) if self.own else ()):
            found.setdefault(m.start(), (m.end(), self.words.get(m[0].lower(), "a name of this machine"), m[0]))
            if i > 4 * MOST: break
        return [(at, *found[at]) for at in sorted(found)][:MOST]

    def look(self, text, lines=True):   # (line, kind, masked), one for each place
        said, line, last = [], 1, 0
        for at, _, kind, word in self.places(text):
            line, last = line + text.count("\n", last, at), at
            said.append((line if lines else 0, kind, mask(word)))
        return said

    def look_in(self, data):   # the bytes of a file
        if b"\0" not in data[:8192]: return self.look(data.decode("utf-8", "replace"))
        # a picture, a UTF-16 text or another binary: the texts that stand in it, and what a camera writes
        texts = "\n".join(t.decode("ascii") for d in (data, data.replace(b"\0", b"")) for t in re.findall(rb"[\x20-\x7e]{6,}", d))
        said = {(0, kind, word) for _, kind, word in self.look(texts, False) if kind != "an e-mail address"}   # chance bytes look like one
        if data[:8] == b"\x89PNG\r\n\x1a\n" and re.search(rb"eXIf|XML:com\.adobe\.xmp", data) or data[:2] == b"\xff\xd8" and b"Exif\0\0" in data[:65536]:
            said.add((0, "data about where or how it was taken (Exif, XMP)", "..."))
        return sorted(said)

    def name(self, path): return [(0, kind + " in its name", word) for _, kind, word in self.look(path, False)]

    def report(self, where, said):
        for at, end, _, word in reversed(self.places(where)): where = where[:at] + mask(word) + where[end:]
        for line, kind, word in said: print("%s%s - %s: %s" % (where.encode("utf-8", "replace").decode(), ":%d" % line if line else "", kind, word))
        return bool(said)


def here(path):   # a file as it is now
    if os.path.islink(path): return os.fsencode(os.readlink(path))
    if not os.path.isfile(path): return b""
    with open(path, "rb") as f: return f.read()


def identity(finder):
    bad = False
    for who in ("AUTHOR", "COMMITTER"):
        address = re.search(r"<([^>]*)>", run("git", "var", "GIT_%s_IDENT" % who))
        if address and address[1] and not finder.public(address[1]):
            bad |= finder.report("the %s of the next commit" % who.lower(), [(0, "an e-mail address that becomes public", mask(address[1]))])
    if bad:
        print("  Use the one GitHub gives you (Settings, Emails), in this clone:  git config user.email <id>+<name>@users.noreply.github.com")
    return bad


def commits(finder, revs):
    bad = False
    tags = git("for-each-ref", "--format=%(refname)", "refs/tags").decode("utf-8", "replace").split() if "--tags" in revs else []
    for rev in list(revs) + tags:   # a tag has a message and an author of its own
        if not rev.startswith("-") and git("cat-file", "-t", rev).strip() == b"tag":
            bad |= finder.report("the tag", finder.look(git("cat-file", "-p", rev).decode("utf-8", "replace"), False))
    new = git("rev-list", *revs, "--not", "--remotes")
    if not new.strip(): return bad
    parts = lambda *a: re.split(r"\x01(?=[0-9a-f]{40})", git("log", "--no-walk=unsorted", "--stdin", *a, given=new).decode("utf-8", "surrogateescape"))[1:]
    for part in parts("--format=%x01%H%n%ae%n%ce%n%B"):   # on their own: with a diff, git leaves out the commits that add nothing
        sha, author, committer, message = (part.split("\n", 3) + [""] * 3)[:4]
        bad |= finder.report(sha[:9], [(0, "the address of its author or committer", mask(a)) for a in sorted({author, committer}) if a and not finder.public(a)])
        bad |= finder.report(sha[:9] + " message", finder.look(message, False))
    for part in parts("--format=%x01%H", "--numstat", "-p", "--cc", "-U0", "--no-renames",
                      "--diff-filter=d", "--no-ext-diff", "--no-textconv", "--no-color", "--src-prefix=a/", "--dst-prefix=b/"):
        sha, _, diff = part.partition("\n")
        short = sha[:9]
        # what it adds, even if a later commit takes it away again: the history is published too
        added, name, columns = {}, "", 0
        for line in diff.split("\n"):
            if stat := re.match(r"(\d+|-)\t(\d+|-)\t(.+)", line) if not columns else None:
                path = codecs.escape_decode(stat[3][1:-1].encode("utf-8", "surrogateescape"))[0].decode("utf-8", "surrogateescape") if stat[3][0] == '"' else stat[3]
                bad |= finder.report(short + " " + path, finder.name(path))
                if stat[1] == "-":   # git shows no lines of it
                    bad |= finder.report(short + " " + path, finder.look_in(git("cat-file", "blob", "%s:%s" % (sha, path))))
            elif line.startswith("diff --"): columns = 0
            elif not columns and line.startswith("+++ "): name = line[6:]
            elif hunk := re.match(r"(@@+) ", line): columns = len(hunk[1]) - 1
            elif columns and "+" in line[:columns]: added.setdefault(name, []).append(line[columns:])
        for n, lines in added.items(): bad |= finder.report(short + " " + n, finder.look("\n".join(lines), False))
    return bad


# ---- a shell command ------------------------------------------------------------------------------------------------------------------------
WRAPPERS = {"if", "then", "else", "elif", "do", "while", "until", "time", "!", "{", "env", "command", "nohup", "sudo", "xargs", "exec", "rtk"}
STAYS = {"curl": {"-o", "--output", "--output-dir", "--cacert", "--capath", "--cert", "-E", "--key", "-c", "--cookie-jar", "-D", "--dump-header", "-K", "--config", "--unix-socket", "--netrc-file"},
         "wget": {"-O", "-P", "-o", "-a", "--directory-prefix", "--output-document", "--ca-certificate"}, "gh": {"-D", "--dir", "-O", "--output"},
         "git": {"-C", "--git-dir", "--work-tree"}}   # options whose value names a place on this machine and is not sent


FILES = {"gh": {"-F", "--body-file", "--notes-file", "--input", "--template", "-T"}, "git": {"-F", "--file", "-t", "--template"},
         "curl": {"-T", "--upload-file"}, "wget": {"--post-file", "--body-file"}}   # options whose value is a file that is sent: what is in it counts, not where it is
HELD = str.maketrans("\x02\x03", "$`")   # a `$` or a backquote that the shell leaves as it is, see bare()


def bare(text):   # without comments, and with every `$` that a quote or a backslash protects marked, so that `$HOME` in a text is only a word
    out, quote, i = [], "", 0
    while i < len(text):
        c = text[i]
        if quote == "'":
            if c == "'": quote = ""
            out.append({"$": "\x02", "`": "\x03"}.get(c, c))
        elif c == "\\" and i + 1 < len(text):
            i += 1
            out.append({"$": "\x02", "`": "\x03"}.get(text[i], c + text[i]))
        elif c == '"' or c == "'" and not quote:
            quote = "" if quote else c
            out.append(c)
        elif c == "#" and not quote and (i == 0 or text[i - 1] in " \t\n;&|("):
            while i + 1 < len(text) and text[i + 1] != "\n": i += 1
        else: out.append(c)
        i += 1
    return "".join(out)


def command(finder, text, folder):
    root, bodies = os.path.realpath("."), []
    def keep(m):   # a here-document belongs to the command it stands in
        bodies.append(m[4].replace("$", "\x02").replace("`", "\x03") if m[1] else m[4])
        return " HEREDOC%d_ %s" % (len(bodies) - 1, m[3])
    text = bare(re.sub(r"<<-?[ \t]*(['\"]?)(\w+)\1([^\n]*)\n(.*?)^\s*\2[ \t]*$", keep, re.sub(r"\\\n", " ", text), flags=re.S | re.M))
    split = shlex.shlex(text, posix=True, punctuation_chars=";&|()<>\n")
    split.whitespace, split.whitespace_split, split.commenters = " \t\r", True, ""
    try: tokens = list(split)
    except ValueError: tokens = text.split()   # a quote that does not close
    segments, joined = [[]], [""]
    for t in tokens:
        if t and not t.strip(";&|()\n"): segments.append([]); joined.append(t)
        else: segments[-1].append(t)
    values, written, bad = {}, {}, False   # what the command sets and writes itself: a file it makes is not there yet when this runs
    def full(name): return os.path.normpath(os.path.join(folder, os.path.expanduser(name)))
    def opened(name):   # (the file as it is, the text the command puts into it), or None
        if not name or len(name) > 1000 or "\0" in name or "\n" in name: return None
        path = full(name)
        made, more = written.get(path, ("", True))
        there = os.path.isfile(path) and more
        return (path if there else "", made) if there or path in written else None
    def filled(words): return "\n".join(re.sub(r"HEREDOC(\d+)_", lambda m: bodies[int(m[1])] if int(m[1]) < len(bodies) else "", w) for w in words)
    for i, words in enumerate(segments):
        words = [re.sub(r"\$\{?(\w+)\}?", lambda m: values.get(m[1], m[0]), w) for w in words]
        for w in words:
            if m := re.match(r"(\w+)=(.+)", w, re.S): values[m[1]] = m[2]
        while words and (words[0] in WRAPPERS or re.match(r"\w+=", words[0])): words = words[1:]
        if not words: continue
        program, before = os.path.basename(words[0]), segments[i - 1] if i and joined[i] == "|" else []
        if program == "cd" and len(words) > 1: folder = full(words[1])
        for k, w in enumerate(words[:-1]):
            if re.fullmatch(r">+\|?", w): written[full(words[k + 1])] = (filled(words[1:k] + words[k + 2:]), w == ">>")
        if program == "tee":
            for w in words[1:]:
                if not w.startswith("-"): written[full(w)] = (filled(before[1:]), "-a" in words)
        if program not in STAYS: continue
        if program == "git":
            at, k = folder, 1
            while k < len(words) and words[k].startswith("-"):
                if words[k] == "-C" and k + 1 < len(words): at = full(words[k + 1])
                k += 2 if words[k] in ("-C", "-c") else 1
            if words[k:k + 1] not in (["commit"], ["tag"], ["notes"]) or not (os.path.realpath(at) + os.sep).startswith(root + os.sep): continue
        if program == "gh" and words[1:3] == ["repo", "clone"]: words = words[:4]
        sent, files, skip = [], [], ""
        for w in words[1:]:
            option, _, value = w.partition("=")
            if skip:
                if skip == "file" and (opened(w) or "=" not in w): files.append(w)
                elif skip == "file": sent.append(w)
                skip = ""
            elif w in STAYS[program] or program == "curl" and re.fullmatch(r"-[a-zA-Z]*o", w) or program == "wget" and re.fullmatch(r"-[a-zA-Z]*[OP]", w): skip = "place"
            elif w in FILES[program]: skip = "file"
            elif option in STAYS[program] and value: pass
            elif option in FILES[program] and value: files.append(value)
            elif w and not w.strip("<>&"): skip = "place" if ">" in w else "file"   # what is written stays here; what is read is sent
            else: sent.append(w)
        said, held = [], []
        for w in files + sent + before:
            for name in re.findall(r"\$\(\s*(?:cat\s|<)\s*['\"]?([^)'\"]+)", w): files.append(name.strip())
            m = re.match(r"(?:[\w.\[\]-]+=)?[@<]?([^;]+)", w)
            if m and opened(m[1]): files.append(m[1])
            elif w not in files: said.append(w)
        for name in files:
            if got := opened(name):
                said.append(got[1])
                if got[0]: held.append(got[0])
        said = filled(said)
        asked = re.search(r"\$\(\s*(?:whoami|hostname|id -\w+|scutil|git config)\b|`(?:whoami|hostname)|\$\{?(?:HOME|USER|LOGNAME|HOSTNAME)\b", said)
        if asked: bad |= finder.report("the command", [(0, "it sends this machine's own details", asked[0])])
        bad |= finder.report("the command", finder.look(said.translate(HELD), False))
        for path in dict.fromkeys(held): bad |= finder.report(os.path.basename(path), finder.look_in(here(path)))
    return bad


# ---- git's hooks ----------------------------------------------------------------------------------------------------------------------------
HOOKS = {"pre-commit": "staged", "commit-msg": 'message < "$1"', "pre-push": "pre-push"}


def install():
    own, folder = os.path.realpath(os.path.join(run("git", "rev-parse", "--git-common-dir"), "hooks")), run("git", "rev-parse", "--git-path", "hooks")
    shared, bad = os.path.realpath(folder) != own, False   # core.hooksPath: other repositories may use that folder
    os.makedirs(folder, exist_ok=True)
    for name, mode in HOOKS.items():
        path, mark = os.path.join(folder, name), "# made by scripts/private.py install"
        line = 'command -v python3 >/dev/null || { echo "python3 is missing: nothing looked for private details" >&2; exit 0; }\nexec python3 -I scripts/private.py ' + mode
        if shared or os.path.exists(path) and mark not in open(path, errors="replace").read():
            print("%s: %s. Add this to it yourself:\n  %s" % (path, "core.hooksPath shares this folder" if shared else "it exists and is not ours", line.split("\n")[1][5:]))
            bad = True
            continue
        with open(path, "w") as f: f.write("#!/bin/sh\n%s\n[ -f scripts/private.py ] || exit 0   # a branch from before it\n%s\n" % (mark, line))
        os.chmod(path, 0o755)
        print("installed " + name)
    return bad


def main(args):
    mode, rest = (args[0] if args else ""), args[1:]
    if mode not in ("tree", "staged", "changes", "push", "pre-push", "files", "text", "message", "command", "install"):
        print("usage: scripts/private.py tree | staged | changes [<path> ...] | push [<rev> ...] | files <path> ... | text | command <folder> | install", file=sys.stderr)
        return 2
    given = sys.stdin.buffer.read().decode("utf-8", "replace") if mode in ("text", "message", "command", "pre-push") else ""
    if mode == "files": rest = [os.path.abspath(p) for p in rest]
    top = run("git", "rev-parse", "--show-toplevel")
    if top: os.chdir(top)
    if mode == "install": return install()
    finder = Finder()
    bad = False
    if mode == "text": bad = finder.report("text", finder.look(given))
    elif mode == "message":   # as git keeps it: no comments, and nothing under the line of `commit -v`
        bad = finder.report("the message", finder.look(re.sub(r"(?m)^#.*\n?", "", re.split(r"(?m)^# -+ >8 -+$", given)[0]), False))
    elif mode == "command": bad = command(finder, given, rest[0] if rest else ".")
    elif mode == "files": bad = any([finder.report(os.path.basename(p), finder.look_in(here(p))) for p in rest])
    elif mode == "push": bad = commits(finder, rest or ["HEAD"])
    elif mode == "pre-push":
        refs = [l.split() for l in given.split("\n") if len(l.split()) == 4]
        refs = [r for r in refs if r[1].strip("0")]   # a branch that is deleted
        bad = any([finder.report(r[2], finder.name(r[2])) for r in refs]) | (commits(finder, [r[1] for r in refs]) if refs else False)
    elif mode == "tree":
        for n in names("ls-files", "-z") + names("ls-files", "-z", "--others", "--exclude-standard"): bad |= finder.report(n, finder.name(n) + finder.look_in(here(n)))
    else:
        base = "HEAD" if run("git", "rev-parse", "-q", "--verify", "HEAD") else run("git", "hash-object", "-t", "tree", "/dev/null")
        staged = names("diff", "--cached", "-z", "--no-renames", "--name-only", "--diff-filter=d", "--ignore-submodules", base)
        if mode == "staged": found = [(n, git("cat-file", "blob", ":" + n)) for n in staged]
        else:
            now = names("diff", "-z", "--no-renames", "--name-only", "--diff-filter=d", "--ignore-submodules", base)
            now += names("ls-files", "-z", "--others", "--exclude-standard", "--", *rest) if rest else []
            found = [(n, here(n)) for n in dict.fromkeys(now)]
        for n, data in found: bad |= finder.report(n, finder.name(n) + finder.look_in(data))
        bad |= identity(finder)
    if bad: print("  Meant to be public? Its owner says so for this clone:  git config --add private.allow \"<the name or address>\"")
    return bad


if __name__ == "__main__":
    try: sys.exit(int(main(sys.argv[1:])))
    except (CannotLook, OSError) as e:
        print("private.py could not look: %s" % e, file=sys.stderr)
        sys.exit(2)
