# Accounts and groups on Nex

The passwd, shadow and group databases behave like a normal Linux box: plain
text files in `/etc`, edited through the usual tool names.

## What ships

BusyBox 1.36.1 applets (symlinked into `/bin`, `/sbin`, `/usr/bin`, `/usr/sbin`):

| tool | what it does |
|---|---|
| `adduser` / `addgroup` | Debian-style wrappers: create the entry, the private group, the home directory from `/etc/skel` |
| `deluser` / `delgroup` | remove the entry (and the home directory with `deluser --remove-home`) |
| `passwd` | set or change a password; reads `/etc/shadow` |
| `chpasswd` | batch `name:password` on stdin |
| `cryptpw` / `mkpasswd` | produce a `$1$`/`$5$`/`$6$` hash for `-p` |
| `su` / `sulogin` / `login` / `getty` | session tools |
| `chsh` is not present; use `usermod -s` |
| `id` / `groups` / `whoami` | read back the databases |

`/usr/sbin/usertool` — the shadow(1) tool family, one binary, dispatched on
`argv[0]` (`useradd`, `usermod`, `userdel`, `groupadd`, `groupmod`, `groupdel`,
`chage`). Source: `user/musl/usertool.c`.

## Common work

```
useradd -m -s /bin/sh -c "Alice A" alice      # user + group alice + /home/alice from /etc/skel
passwd alice                                   # set the password (shadow entry)
usermod -aG wheel,video alice                  # append to supplementary groups
usermod -G users alice                         # replace the supplementary list
usermod -L alice   /  usermod -U alice         # lock / unlock the password
usermod -d /home/a2 -m alice                   # move the home directory
userdel -r alice                               # remove user and home
groupadd devs ; groupmod -n developers devs ; groupdel developers
chage -M 90 -W 14 alice ; chage -l alice       # password aging
```

## Ranges and defaults

- `/etc/login.defs` — `UID_MIN..UID_MAX` 1000..60000, `GID_MIN..GID_MAX`
  1000..60000, system accounts 100..997, `USERGROUPS_ENAB yes`.
- `/etc/default/useradd` — `HOME=/home`, `SHELL=/bin/sh`, `SKEL=/etc/skel`,
  `CREATE_HOME=yes`, default group `users` (gid 100).
- `/etc/skel` — `.profile`, `.mkshrc`.
- `/etc/shadow` — root has an empty password hash and the console logs in as
  root directly, so `su` from another account needs no password until you set
  one with `passwd`.
- Hashes are SHA-512 (`$6$`): busybox is built with
  `CONFIG_FEATURE_DEFAULT_PASSWD_ALGO="sha512"`, and `chpasswd -a sha512`,
  `cryptpw -m sha512`, `passwd -a md5` and friends still override it.

## What the kernel does and does not do

The Nex kernel is single-user and does not model file ownership:

- `chown`/`fchownat` are accepted and discarded, so `ls -l` always shows
  `root root` and the uid/gid in `/etc/passwd` is bookkeeping for the
  databases and for `id`.
- `setgroups`/`getgroups` report an empty list and `link` gives a copy rather
  than a second name for the same inode. That is enough for `su` (no groups to
  set) and for the `/etc/passwd-` `/etc/shadow-` backups `passwd` keeps.
- `setuid`/`setgid` and friends are accepted and discarded, so `su alice`
  starts a shell that still runs as root. `login`/`getty` gate on the password
  file, not on a privilege change.
- File modes (`chmod`, `umask`) are real; permission checks on open are real.

Everything the account tools need — reading and rewriting `/etc/passwd`,
`/etc/group`, `/etc/shadow`, creating directories, copying `/etc/skel` — works
as on any other Linux.
