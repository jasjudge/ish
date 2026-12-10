# shellix-test

`shellix-test` checks that Shellix works on your iPhone or iPad. It runs Shellix's own tests and tries common
programs (strace, Python, Node, gcc, git, ssh and more), then writes the results to a file, `test.out`.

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
4. Send `test.out` with the [Test results form](https://github.com/jasjudge/shellix/issues/new?template=test-results.yml).
   It's in your home folder; in the Files app it's under Shellix. If you don't have a GitHub account, email it to
   shellix@jasjudge.com.

To run only some checks, name them: `shellix-test ssh node`. To leave some out, use `-s`: `shellix-test -s ssh -s node`.
If a check takes too long, press Ctrl-\\ to skip it and go on with the next one. Ctrl-C stops the whole test, and the
results so far are kept.

To remove everything afterwards: `apk del shellix-test`.

## What's in test.out

The Shellix and iOS versions, the number of processor cores, the amount of memory, whether Shellix's precompiled code
is in use, and every check marked PASS or FAIL with the last lines of its output. It has no personal information:
no device name, no files of yours, and no network addresses.

## For maintainers

`build.sh` builds the package's files from this source tree. The package itself is made in
[shellix-repo](https://github.com/jasjudge/shellix-repo), in `packages/shellix-test`.
