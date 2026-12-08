# Shellix is not a security boundary!

The goal of this project is to support a Linux shell on iOS. Its security model assumes that the app is running in the iOS sandbox and is used by a single person. The project is focused on compatibility and speed, and permissions inside Shellix are only loosely checked. Please don't use it to isolate programs that you don't trust, or for production.

This means that most types of bugs that are security issues in other projects are ordinary bugs in Shellix. That includes missing permission checks, memory corruption, and thread safety issues.

Please report bugs as [GitHub issues](https://github.com/jasjudge/shellix/issues).

Real security bugs should be very rare, but they're possible: for example, something that lets someone else run code in Shellix without your consent. Issues are public, so if you think you found one of those, please [report it privately](https://github.com/jasjudge/shellix/security/advisories/new) instead.
