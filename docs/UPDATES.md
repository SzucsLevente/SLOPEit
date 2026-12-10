# STRATA updates

How a STRATA machine gets updates, what the project owner sets up once, how
to publish an update, and how it is secured and tested.

## 1. How updates reach a machine

| Packages | Come from | Signed by |
|---|---|---|
| Debian's (kernel, libraries, programs), security fixes included | `deb.debian.org`, `security.debian.org` (`/etc/apt/sources.list.d/debian.sources`) | Debian's archive keys |
| STRATA's own: `strata-wm`, `strata-shell`, `strata-settings`, `strata-install`, `strata-greet`, `strata-theme`, `strata-base`, `strata-prefetch`, `strata-fonts`, `strata-archive-keyring` | STRATA's repository on GitHub Pages, `https://szucslevente.github.io/SLOPEit` (`/etc/apt/sources.list.d/strata.sources`) | STRATA's repository key, `/usr/share/keyrings/strata-archive-keyring.asc` |

The source, the key and the rules below come in the package
`strata-archive-keyring`, so a new key or address reaches machines as an
ordinary update.

**Finding updates.** `strata-update.timer` (strata-base) wakes once a day,
never earlier than 15 minutes after boot, so it never competes with start-up on
a hard disk. If the package lists are older than six days, it refreshes them
(about 22 MB the first time, much less afterwards: apt fetches differences),
at the lowest CPU and disk priority, and not on battery or on the live
system. It replaces Debian's `apt-daily.timer`, which wakes twice a day and
stays switched off (ARCHITECTURE.md §2.3).

**Telling the user.** After every list refresh and every package change, apt
counts the waiting updates into `/var/lib/strata/updates-available`. In each
session, the user units `strata-update-notify*.path` watch that file
(inotify: no wake-ups while it does not change) and, once the desktop is up,
show administrators one notification: "N updates are ready … Settings ›
Updates installs them." The same list is announced once.

**Installing.** Settings › Updates › "Install the updates" runs
`apt-get full-upgrade` through strata-admin (polkit asks for the password).
"Install security updates automatically" installs unattended-upgrades and
switches on apt's two daily timers; it then installs Debian's security fixes
and STRATA's updates by itself.

## 2. Security

- **Signed.** apt (with `sqv`) accepts the repository only with a valid
  signature from STRATA's key; a changed or unsigned index is refused
  (tested, §5).
- **Only STRATA's packages.** `/etc/apt/preferences.d/strata` gives every
  package from STRATA's host priority −1 except those named `strata-*`, so the
  repository can never replace a Debian package, even if someone could sign
  for it (tested with a signed fake `nano`, §5). The pin is on the host name,
  which the repository cannot change.
- **The key is the weak point.** Whoever holds the secret key can publish
  `strata-*` packages that every STRATA machine installs as root. It lives
  only in the GitHub secret and an offline backup; it is generated on the
  owner's computer, never on a build machine (§3).
- **No expiry date.** A machine that was off for years must still accept the
  next update. To replace the key: put the new public key in
  `packaging/keys/strata-archive-keyring.asc`, publish one release signed with
  the old key (it carries the new key in `strata-archive-keyring`), then switch
  the secret to the new key.

## 3. One-time setup (project owner)

1. On your own computer, in a checkout of this repository:

   ```bash
   packaging/repo-key.sh
   ```

   It creates the key, writes the public half to
   `packaging/keys/strata-archive-keyring.asc` and the secret half to
   `strata-repo-signing-key.asc`.
2. Commit and push `packaging/keys/strata-archive-keyring.asc`.
3. On GitHub, Settings › Secrets and variables › Actions › New repository
   secret: name `STRATA_REPO_SIGNING_KEY`, value: the whole content of
   `strata-repo-signing-key.asc`. Keep a copy offline, then delete the file.
4. On GitHub, Settings › Pages › Build and deployment › Source:
   **GitHub Actions**.
5. Build new images. Only images built after step 2 contain
   `strata-archive-keyring`; machines installed from older images (0.7 and
   before) have no STRATA update source and need `strata-archive-keyring`
   installed once by hand (from the repository's `pool/main/`).

## 4. Publishing an update

1. Raise `STRATA_VERSION` in `build/config/build.conf` (0.7 → 0.7.1: apt
   installs only higher versions) and commit.
2. Tag and push:

   ```bash
   git tag v0.7.1
   ```

   ```bash
   git push origin v0.7.1
   ```

3. `.github/workflows/publish-packages.yml` builds the packages in a Debian 13
   container (the same packages `tests/reproducible.sh` checks), signs the
   repository with `packaging/publish-repo.sh` and deploys it to GitHub Pages.
   It refuses a tag that does not match `STRATA_VERSION`, and a secret key
   that is not the committed public key.
4. Machines see the update at their next weekly refresh, or at once with
   Settings › Updates › "Check now".

The repository holds the latest version only: a machine cannot go back to an
earlier STRATA version through apt.

## 5. Tests

`tests/updates-test.sh` (also in `tests/run-all.sh` as `updates`) builds
STRATA's packages as the next version with a throwaway key, publishes them on
a local web server and, on the ISO's root filesystem, checks 15 things:
signing with the trusted key and refusing another one; the new strata-base,
the update units (`systemd-analyze verify`) and the keyring package install;
apt verifies the repository and refuses a tampered index; every STRATA package
is offered and counted; a signed fake `nano` 99 in the repository is never a
candidate and never installed; unattended-upgrades would install STRATA's
updates (when Debian's mirror is reachable); the upgrade installs; afterwards
nothing STRATA is counted; the weekly check does not refresh twice in a week.

`tests/shell/headless-test.sh` sends the notification to the real shell: it
appears, the same list is not announced twice, and an empty list forgets it.

Not tested here: the GitHub workflow itself (it runs on GitHub, after the
key and the secret exist).
