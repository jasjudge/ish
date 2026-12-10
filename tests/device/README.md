# shellix-test

`shellix-test` checks that Shellix works on your iPhone or iPad. It runs Shellix's own tests and tries common
programs (strace, Python, Node, gcc, git, ssh and more), then writes the results to a file named like `Shellix_1.0-824_iOS27.3_iPhone19,4_2026-12-10_2144.txt`: the Shellix
version and build, the iOS version, the device's model code, and the date and time.

## Running it

1. Add shellix-repo, the extra apps repository for Shellix (once):
   ```
   wget -qO- https://jasjudge.github.io/shellix-repo/install.sh | sh
   ```
2. Install the test. It also installs the programs it tries, about 300 MB, so you need internet:
   ```
   apk add shellix-test
   ```
3. Run it, and keep Shellix open and on screen. It takes about 10 to 30 minutes:
   ```
   shellix-test
   ```
4. Send the results. In a TestFlight version of Shellix, the easiest way is **Settings → Debug Report → Send Test
   Results**, which opens an email with the file attached. You can also send the file with the
   [Test results form](https://github.com/jasjudge/shellix/issues/new?template=test-results.yml), or email it to
   shellix@jasjudge.com. It's in your home folder (in the Files app, under Shellix), and `share` sends it from the
   terminal: `share Shellix_*.txt`.

To choose the file name yourself, use `-o`: `shellix-test -o results.txt`. To run only some checks, name them: `shellix-test ssh node`. To leave some out, use `-s`: `shellix-test -s ssh -s node`.
If a check takes too long, press Ctrl-\\ to skip it and go on with the next one. Ctrl-C stops the whole test, and the
results so far are kept.

To remove everything afterwards: `apk del shellix-test`.

## What's in the results

The Shellix and iOS versions, the number of processor cores, the amount of memory, whether Shellix's precompiled code
is in use, and every check marked PASS or FAIL with the last lines of its output. It has no personal information:
no device name, no files of yours, and no network addresses. The model code (like `iPhone19,4`) is the kind of phone or
iPad, not which one.

## For maintainers

`build.sh` builds the package's files from this source tree. The package itself is made in
[shellix-repo](https://github.com/jasjudge/shellix-repo), in `packages/shellix-test`.
