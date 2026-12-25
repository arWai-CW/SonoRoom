# Code signing policy

SonoRoom's Windows releases are unsigned until SignPath Foundation approves the
project and the maintainer enables release signing. Once enabled: free code
signing provided by [SignPath.io](https://signpath.io), certificate by
[SignPath Foundation](https://signpath.org).

- **Committers and reviewers:** [arWai-CW](https://github.com/arWai-CW). Changes
  from other contributors are reviewed before merging.
- **Signing approvers:** [arWai-CW](https://github.com/arWai-CW). Both signing
  requests for each release require manual approval.

SignPath signs the Windows setup EXE and `SonoRoom.exe` inside both the installer
and the portable ZIP. The ZIP itself and the bundled OBS Studio plugin
(`obs-plugin/sonoroom-obs-source.dll`) are not Authenticode-signed. Older releases
are not retroactively signed.

## Privacy policy

SonoRoom has no default room server. When you join a room or open the lobby,
the app uses the server address you configured and shares connection and
room information, such as your display name, with that server. Room
participants exchange audio and other session data directly where possible;
if direct audio fails and the server supports relay, audio can go through
that same server. Room traffic is not encrypted. Use a server you trust;
its operator controls how it handles your data.

The standalone app checks for updates at launch by default. It contacts the
GitHub Releases API; GitHub receives standard request information such as
your IP address. You can turn off launch checks in Settings. Update downloads
and openings of the release page require your approval. See the
[GitHub privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement)
for GitHub's handling of requests.
