# Governance

How S.A.K. Utility is run: who does what, how decisions are made, and what happens if the maintainer stops.

## Roles

| Role | Who | What they do |
|---|---|---|
| **Maintainer** | Randy Northrup ([@RandyNorthrup](https://github.com/RandyNorthrup)) | Decides what goes in. Reviews and merges pull requests. Answers issues and [security reports](SECURITY.md). Makes and signs the releases |
| **Contributor** | Anyone who opens an issue, a pull request or a discussion | Follows the [Code of Conduct](CODE_OF_CONDUCT.md) and [CONTRIBUTING.md](CONTRIBUTING.md). Answers review questions about their change |
| **Discord moderator** | The members marked as moderators on the [Discord server](https://discord.gg/pMh2n9kSK3) | Handle reports under the Code of Conduct |

Access to the sensitive parts of the project goes with the Maintainer role: write access to the repository, the release
workflow, and the private security reports. The person named under [Access continuity](#access-continuity) holds the
owner's credentials only for an emergency and has no access in day-to-day work; they aren't listed here by name.

The project uses AI coding agents. They are tools, not members: they work under [AGENTS.md](AGENTS.md), and the
maintainer is responsible for what they change.

## How decisions are made

This is a project with one maintainer, and the maintainer makes the final decision.

1. Ideas and problems go into an [issue](https://github.com/RandyNorthrup/S.A.K.-Utility/issues) or a
   [discussion](https://github.com/RandyNorthrup/S.A.K.-Utility/discussions). Anyone can take part.
2. The decision and its reason are written down in that issue, marked **Decided** with the date. A decision that stays
   in force also goes into the document it affects: [AGENTS.md](AGENTS.md) for working rules,
   [docs/UI_STANDARD.md](docs/UI_STANDARD.md) for the look, [docs/ROADMAP.md](docs/ROADMAP.md) for the plan.
3. If you disagree, say so in the same issue, with your reasons. New facts can change a decision. If you still
   disagree, the maintainer's decision stands.

A pull request is accepted when it meets [docs/CODE_REVIEW.md](docs/CODE_REVIEW.md).

## Releases

The maintainer chooses the version number and publishes the release. A release must pass the release bar in
[docs/RELEASE_READINESS.md](docs/RELEASE_READINESS.md). Only the latest release gets fixes
([SECURITY.md](SECURITY.md#supported-versions)).

## Getting more access

Nobody needs write access to contribute: pull requests from a fork are the normal way.

Write access, or access to security reports or to releases, is given only by the maintainer, and only after a review:

- the person has a record of merged changes here, and it is clear which account on GitHub is theirs
- their GitHub account uses two-factor sign-in
- they get the lowest role that is enough for the work

Access is removed when it is no longer needed. A change of roles is a change to this file.

## Access continuity

The project must be able to carry on if the maintainer dies, is incapacitated, or otherwise can't or won't continue.
For that:

- **A trusted person holds the repository owner's credentials** and can act on the project if the maintainer can't.
  Within a week of that being confirmed they can create and close issues, accept pull requests and publish releases, or
  hand the repository to a new maintainer.
- **Releases need no key that a person must hand over.** A release is built, signed and published by
  [.github/workflows/release.yml](.github/workflows/release.yml) on GitHub's runners when a version tag is pushed. So
  whoever controls the repository can release.
- **Everything needed to carry on is public**: the source with its full history, the build and release workflows, the
  tests, the issues and the plan.
- **The license allows anyone to continue.** S.A.K. Utility is under the [GNU AGPL v3](LICENSE); anyone may fork it and
  carry on. A fork signs its releases with its own name: a file that is signed by anyone but Randy Northrup is not an
  official release.
- **The copy you have keeps working.** S.A.K. needs no server of ours.

What this does not change: one person knows the whole program, so reviews, fixes and releases wait while the maintainer
is away. More maintainers would fix that. If you want to become one, start with a few pull requests, then say so in a
[discussion](https://github.com/RandyNorthrup/S.A.K.-Utility/discussions).
