# Releases

A release has one archive with the programs for all systems, and the file `SHA256SUMS`. The plugin contains the hash of the archive (`plugin/programs.sha256`), so it accepts only this file.

```
alr-<version>/
  alr.exe, alr-broker.exe     the Controller
  script/                     the library for Scripts
  kit/                        the Setup Kit: setup.ps1, setup.sh and alr-target for three systems
  licenses/                   OpenSSL, LZ4, musl, LGPL and GPL
  SHA256SUMS                  the hash of each file
```

## Make a release

1. Look for new versions of OpenSSL and LZ4 (`cmake/AlrOpenSSL.cmake`, `cmake/AlrLz4.cmake`).
2. Increase the version in `CMakeLists.txt` and in `tests/CMakeLists.txt`. Two builds with one version never update each other. Do not change `plugin/`.
3. Merge it, and wait until CI is green for that commit.
4. Push the tag `v<version>` of that commit. The workflow `release.yml` builds the programs, tries the archive with the plugin, and makes a **draft** release. Nobody else can see it.
5. Get the hash, and put it in the plugin:
   ```
   gh release download v<version> --pattern SHA256SUMS --dir <new folder>
   bash release/pin.sh <new folder>/SHA256SUMS
   ```
6. Publish the draft. Never change its files after that.
7. Commit the two changed files in `plugin/` and merge them. Users get the new version with the next update of the plugin. This must come after step 6, or the download fails.

A run of the workflow by hand does everything except the draft.

## Why

- The programs come from the presets `windows-release` and `linux-release`. In the builds of CI, a test can answer in the place of a person, so `release/pack.sh` refuses them.
- The hash is in the plugin and not only beside the archive. A person who can change only the files of the release can then not change the programs.
- The archive has no signature. That needs a certificate, and the person must decide about it.
