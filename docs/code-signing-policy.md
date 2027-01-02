# Code Signing Policy

Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

> **Note:** Signing integration is prepared in `.github/workflows/build-windows.yml` and will become active once approved by the SignPath Foundation.

## Team roles and accountability

- **Project owner / Author / Approver:** [Nguyen Thai Son (`@isthaison`)](https://github.com/isthaison)
- **Committers & Reviewers:** Members with write access to [`isthaison/gotv`](https://github.com/isthaison/gotv) (currently `@isthaison`).
- **Branch protection:** The `main` branch is protected; all changes go through Pull Requests with force-push and branch deletion disabled.
- **Release signing approval:** Only release artifacts built directly from public GitHub Actions workflows in this repository may be submitted for signing. Signing requests require explicit maintainer approval.

## Scope of signed artifacts

- Only first-party binaries and installers built from the public source code in [`isthaison/gotv`](https://github.com/isthaison/gotv) are submitted for signing via SignPath.
- Third-party upstream binaries are **not** signed with this project's SignPath profile.
- All signed artifacts preserve accurate PE metadata (`ProductName`, `ProductVersion`, `FileDescription`) matching the repository version.

## Privacy policy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

Full privacy policy: <https://isthaison.github.io/gotv/privacy.html>

## Security and reporting

If you discover a security issue or suspect tampering with a signed release, please open an issue or report it privately through GitHub Security Advisories at <https://github.com/isthaison/gotv/security>.
