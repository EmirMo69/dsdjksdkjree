# Windows installer signing

The Windows NSIS installer is unsigned unless a publisher-provided Authenticode certificate is configured. The CI workflow can sign the installer during the manual release-validation run.

## Required GitHub Actions secrets

Configure these repository secrets under **Settings → Secrets and variables → Actions**:

- `WINDOWS_CERTIFICATE_BASE64`: the Base64 representation of a PFX/PKCS#12 file containing the Code Signing certificate and private key.
- `WINDOWS_CERTIFICATE_PASSWORD`: the PFX password.

Create the Base64 value locally in PowerShell (the PFX itself must never be committed):

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes('C:\path\to\codesign.pfx')) | Set-Clipboard
```

Paste the clipboard value into the `WINDOWS_CERTIFICATE_BASE64` secret and enter the PFX password only in the separate password secret. Do not put either value in source files, workflow arguments, logs, or issue comments.

## Workflow behavior

Signing runs only when the `Backgammon validation` workflow is started manually with `build_installer=true`.

- If both secrets exist, CI imports the PFX into a temporary runner file, signs the NSIS installer with SHA-256 and a trusted timestamp, verifies the Authenticode signature, and deletes the temporary PFX.
- If the secrets are absent, signing is skipped. The artifact integrity manifest reports the actual Authenticode status and does not claim that the publisher is verified.
- CI also records the installer SHA-256, signer subject/thumbprint when available, commit SHA, and workflow run ID.

Use a legitimate Windows Authenticode Code Signing certificate whose private key is controlled by the project owner. A valid signature improves publisher identity and file integrity, but does **not** guarantee that SmartScreen or ESET/NOD32 will immediately trust a new binary or suppress every heuristic detection.

If ESET continues to detect the signed installer, retain its exact Detection name and submit the exact file/hash through ESET's official false-positive analysis process. Do not disable antivirus protection or add broad exclusions as a release workaround.
