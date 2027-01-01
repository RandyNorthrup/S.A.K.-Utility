# Code review

How a change to S.A.K. Utility is reviewed, what is checked, and what it needs to be merged. This is for contributors,
so you can check your own change first, and for anyone who reviews.

## How it works

1. You open a pull request against `dev` and fill in its template.
2. CI builds it and runs the tests and the code checks. A reviewer starts when CI is green, or earlier if you ask for
   help with a failure.
3. The maintainer reads the whole change, not only the summary, and comments on the lines. AI tools may help to find
   problems; the maintainer decides.
4. You answer each comment with a change or with a reason. A reason is fine.
5. When everything below is met, the maintainer merges it.

One person reviews everything, so it can take a while. If nothing has happened after two weeks, write a comment on the
pull request.

Changes by the maintainer go through the same CI and the same list. There is one maintainer, so most of them are not
read by a second person. Reviews by others are welcome, on any open pull request, and do not need write access.

## What is checked

**The change itself**

- It does what its description says, and nothing else. Two topics are two pull requests.
- It belongs in S.A.K.: useful to a technician, and not already there under another name.
- It fixes the cause, not the symptom.
- It is the simplest way that works. Existing functions are used instead of new copies.

**Correct and safe to use**

- Errors are shown and logged, and then the work stops. There is no silent fallback, and nothing reports success that
  did not happen.
- Loops, buffers and waits have limits.
- Work that takes time is not done in the window's thread, and can be canceled.
- Files, disks and settings are in a sensible state when it fails or is canceled halfway.

**Security** (see the [assurance case](ASSURANCE_CASE.md))

- Data from files, disks, web pages, AI models and servers is checked before it is used.
- Paths are handled without following links, and writes go through `sak::no_follow` where others could write.
- Administrator work goes through the helper's list of tasks. A new task needs a reason, and its values are checked.
- No secret in the code, the tests, the logs or the commit messages.
- New cryptography follows [CRYPTOGRAPHY.md](CRYPTOGRAPHY.md), and the file is updated.
- A new dependency follows the [rules for dependencies](ARCHITECTURE.md#dependencies), and its license is listed.

**Tests**

- New functionality comes with automated tests, and a bug fix with a test that fails without the fix. Say in the pull
  request that you saw it fail.
- Tests check behavior, also for bad input, and leave nothing behind on the PC.
- What you could not run, such as a real disk or administrator rights, is named as not tested.

**Style**

- It follows [CODING_STANDARDS.md](CODING_STANDARDS.md). CI checks most of it, so a reviewer looks at what a tool cannot
  see: clear names, clear comments that say why, no dead code.
- A warning is fixed, not silenced. If it really cannot be fixed, the reason stands beside it.

**The window** (see the [UI standard](UI_STANDARD.md))

- It looks and reads like the rest of the program, in the light and the dark theme.
- It works with the keyboard alone, and controls have a name for screen readers.
- Text is short and plain, and wrapped in `tr()`.

**Documents**

- Every document the change makes wrong is corrected in the same pull request.
- The [changelog](../CHANGELOG.md) has a line for anything a user notices.

## What a change needs to be merged

- CI is green, with no check skipped or switched off.
- Every review comment is answered and resolved.
- Every commit is signed off ([CONTRIBUTING.md](../CONTRIBUTING.md#sign-off-your-commits)).
- The maintainer approves it.

A change that is not accepted gets the reason in writing. [GOVERNANCE.md](../GOVERNANCE.md#how-decisions-are-made) says
what you can do if you disagree.
