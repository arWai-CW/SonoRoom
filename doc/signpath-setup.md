# SignPath Foundation application and Windows signing setup

Wai: the application, consent, account setup, and signing approvals must
come from you as the maintainer. Until the Foundation approves the project
and you enable signing, Windows releases continue to ship unsigned.

## Apply

1. Review the [Foundation terms](https://signpath.org/terms) and enable MFA on
   GitHub. Review and merge the signing integration so that the policy is on
   the public default branch. In **Releases → latest release → Edit**, add
   `[Code signing policy](https://github.com/arWai-CW/SonoRoom/blob/main/CODE_SIGNING.md)`
   to the Windows download instructions and save. Keep the existing unsigned
   warning for that release.
2. Check eligibility before consenting. SonoRoom is a maintained, public
   GPLv3 project with published Windows builds. The Windows build uses the
   GPLv3 option for the pinned Steinberg ASIO SDK. Verify that all shipped
   components meet the Foundation's open-source and non-dual-licensing rules.
   SonoRoom is publicly credited as a modified fork of SonoBus, but GitHub
   does not mark this repository as a fork. The upstream
   [SonoBus 1.7.2 Windows release](https://github.com/sonosaurus/sonobus/releases/tag/1.7.2)
   includes an Authenticode-signed installer. Disclose the separate repository
   and ask the Foundation to confirm that the visible attribution and actual
   release branch lineage meet its upstream requirements. Do not describe
   SonoRoom as a GitHub fork or claim reputation from SonoBus as your own.
3. Open the [free subscription application](https://signpath.org/apply) and
   use these answers:

   | Field | Answer |
   | --- | --- |
   | Project Name | SonoRoom |
   | Repository URL | https://github.com/arWai-CW/SonoRoom |
   | Homepage URL | https://github.com/arWai-CW/SonoRoom |
   | Download URL | https://github.com/arWai-CW/SonoRoom/releases/latest |
   | Privacy Policy URL | https://github.com/arWai-CW/SonoRoom/blob/main/CODE_SIGNING.md#privacy-policy |
   | Wikipedia URL (optional) | Leave blank unless there is a SonoRoom article. |
   | Tagline | Low-latency audio rooms for remote music and collaboration. |
   | Category | Audio |
   | Description | SonoRoom is a GPLv3 fork of SonoBus for low-latency audio over the internet or a local network. It lets people create and join rooms for remote music sessions and collaboration using a server they choose. |
   | Reputation | Start with [published releases](https://github.com/arWai-CW/SonoRoom/releases) and [public activity](https://github.com/arWai-CW/SonoRoom/activity). Add real SonoRoom download statistics, user discussions, or coverage if available. These links show the project's history; they are not a claim of widespread use. |
   | Maintainer Type | Individual maintainer(s), if that still describes the project. |
   | Build System | GitHub Actions |
   | First Name, Last Name, Email | Enter your own name and the email you want to use for SignPath. |
   | Company Name | Leave blank unless applicable. |
   | Primary Discovery Channel / exact source | Select how you discovered SignPath; the exact source is optional. |

4. Read and agree to the Code of Conduct and the required personal-data
   consent if you accept them. Marketing consent is optional. Complete the
   reCAPTCHA if prompted and click **Submit**. Reply to any follow-up from
   SignPath. Do not enable release signing while approval is pending.

## After approval

1. Accept the SignPath invitation and enable MFA there. In SignPath, go to
   **Trusted Build Systems → Add predefined → GitHub.com**. In **Projects**,
   create or open the SonoRoom project. In its settings, set the repository
   URL to `https://github.com/arWai-CW/SonoRoom` and add **GitHub.com** under
   **Trusted build systems**. Install the
   [SignPath GitHub App](https://github.com/apps/signpath) for SonoRoom if
   SignPath requires it for audit-log evaluation during onboarding.
2. In the project, add two **Artifact Configurations** using the custom XML
   editor. Set the slugs to `windows-app` and `windows-installer` and paste the
   matching [app XML](../.signpath/artifact-configurations/windows-app.xml) and
   [installer XML](../.signpath/artifact-configurations/windows-installer.xml).
   Each signs one EXE in its GitHub artifact ZIP, enforces the `SonoRoom`
   product name, and matches the product version sent by CI.
3. Under **Signing Policies**, create or open the release policy (for example,
   `release-signing`). Select the Foundation-issued certificate, enable
   trusted build system verification and **Verify origin**, and enable **Use
   approval process** with one required approval. Under **Users**, create a
   [CI user](https://docs.signpath.io/users#ci) and record its API token.
   Add that user to **Submitters** for this policy and yourself to
   **Approvers**; do not allow self-approval. Confirm with SignPath that the
   origin policy permits this workflow on release tags from `main` and on
   `main` itself for the non-publishing test below. Restrict who can create
   `v*` tags and merge to `main` in GitHub, and review workflow/build changes
   before merging. Use
   [SignPath's GitHub guide](https://docs.signpath.io/trusted-build-systems/github)
   and any policy settings required by the Foundation.
4. In GitHub, open **Settings → Secrets and variables → Actions → Secrets**.
   Click **New repository secret** and save the CI submitter's SignPath API
   token as `SIGNPATH_API_TOKEN`. Under **Variables → New repository variable**,
   add:

   | Variable | Value |
   | --- | --- |
   | `SIGNPATH_ORGANIZATION_ID` | The ID from your SignPath organization URL. |
   | `SIGNPATH_PROJECT_SLUG` | The SonoRoom project slug shown in SignPath. |
   | `SIGNPATH_SIGNING_POLICY_SLUG` | The Foundation certificate policy slug from step 3. |

5. Leave `SIGNPATH_RELEASE_ENABLED` unset. In **Actions → Desktop standalone
   → Run workflow**, choose **main**, check **Request Windows signing without
   publishing a release**, and click **Run workflow**. In SignPath, open the
   pending requests and check that the origin is this workflow run and the
   version matches the build. Approve the app request first, then the
   installer request after bundling. Approve each while CI is waiting
   (up to one hour per request). This uses the approved Foundation certificate,
   not a self-signed test certificate, so Windows can validate trust. The run
   uploads a signed `SonoRoom-windows-x64` artifact but does not make a release.
   The Windows job validates the signatures, tests the installer, and checks
   that the installed executable matches the portable copy.
6. After a successful run, set the repository variable
   `SIGNPATH_RELEASE_ENABLED` to `true`. Each new `v*` release uses the same
   two approvals. The installer checksum is generated from the signed file.
   A rejected request, timeout, missing setting, or invalid signature stops
   publication; CI never silently falls back to unsigned when signing is
   requested. To intentionally return to unsigned releases, remove
   `SIGNPATH_RELEASE_ENABLED` before starting a new release run.
