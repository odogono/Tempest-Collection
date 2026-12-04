# Two-stage macOS notarization and strict single-Team-ID signing

When `tools/package_macos.sh` signs with a non-`-` `CODESIGN_IDENTITY`, it automatically enables Hardened Runtime (`--options runtime`) and secure timestamping (`--timestamp`) inside-out across every bundled Mach-O without adding `com.apple.security.cs.disable-library-validation`, and when `--notarize` is enabled it runs two separate `xcrun notarytool submit --wait` stages: notarizing and stapling the staged `.app` before creating the `.zip` and `.dmg`, then signing, notarizing, and stapling the `.dmg` before moving it into place. Ad-hoc `--hardened-runtime` builds (`CODESIGN_IDENTITY="-"`) still inject `disable-library-validation` automatically because ad-hoc dylibs have no Team ID, while Developer ID builds rely on uniform Team-ID signing so `txk` only carries `com.apple.security.cs.allow-jit`.

## Considered Options

- **Single `.dmg` notarization submission**: Building and signing the `.dmg` first and submitting only the `.dmg` notarizes both the `.dmg` and the `.app` inside it in one round-trip, saving 1–3 minutes per release. Rejected because the `.app` *inside* the `.dmg` remains unstapled, so dragging `TempestCollection.app` to `/Applications` on an offline Mac cannot verify a local ticket on the `.app` itself.
- **Unconditionally grant `disable-library-validation` on Developer ID builds**: Would unify ad-hoc and Developer ID entitlement paths in `tools/package_macos.sh`, but weakens Hardened Runtime library validation unnecessarily when all bundled dylibs (`tempest_libretro.dylib`, `vita3k_libretro.dylib`, `libMoltenVK.dylib`, `libsndfile.1.dylib`) are signed with the same Developer ID Team ID.
- **Notarize `$APP_OUT` and `$DMG_PATH` in place after writing them**: Simpler than staging, but a failed or rejected notarization would clobber a previously valid `dist/TempestCollection.app` or `.dmg`.

## Consequences

- Both `dist/TempestCollection.app` (including the copy inside `.zip` and `.dmg`) and the `.dmg` carry their own stapled tickets so Gatekeeper (`spctl --assess` and offline Macs) can verify them offline, while `xcrun stapler validate` runs as an online release check against Apple's ticketing service during packaging.
- Any notarization failure (including a DMG rejection after the `.app` was accepted) or non-`Developer ID Application` certificate pre-flight mismatch fails before overwriting `$APP_OUT`, `.zip`, or `.dmg`, and automatically prints `xcrun notarytool log <submission-id>` for diagnosis.
- Default ad-hoc packaging (`CODESIGN_IDENTITY="-"`) remains completely offline with zero Apple account or network dependencies.
