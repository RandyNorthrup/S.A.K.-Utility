# Contributing to S.A.K. Utility

Thank you for your interest in contributing to S.A.K. Utility! This document provides guidelines and instructions for contributing to the project.

## Table of Contents

- [Code of Conduct](#code-of-conduct)
- [Getting Started](#getting-started)
- [How to Contribute](#how-to-contribute)
- [Sign off your commits](#sign-off-your-commits)
- [Coding Standards](#coding-standards)
- [Testing](#testing)
- [Accessibility and language](#accessibility-and-language)
- [Pull Request Process](#pull-request-process)

## Code of Conduct

Everyone taking part in this project follows the [Code of Conduct](CODE_OF_CONDUCT.md). It also says how to report
a problem. [GOVERNANCE.md](GOVERNANCE.md) says who decides what.

**Found a security problem?** Do not open an issue. Report it privately: [SECURITY.md](SECURITY.md).

## Getting Started

### Prerequisites

- **Windows 10/11** (x64)
- **Visual Studio 2022** with C++ Desktop Development
- **CMake 3.28+**
- **Qt 6.11.3** (msvc2022_64) - the version CI builds and releases with; CMake requires 6.11
- **[vcpkg](https://vcpkg.io/)**, with its folder in the `VCPKG_ROOT` environment variable
- **Python 3**, for the tests and the code checks
- **Git**

Everything but Visual Studio and Windows itself is free and open-source software.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) shows how the program is built up. Read it before a first change.

### Setting Up Your Development Environment

1. **Fork the repository** on GitHub

2. **Clone your fork**:
   ```powershell
   git clone https://github.com/YOUR_USERNAME/S.A.K.-Utility.git
   cd S.A.K.-Utility
   ```

3. **Add upstream remote**:
   ```powershell
   git remote add upstream https://github.com/RandyNorthrup/S.A.K.-Utility.git
   ```

4. **Configure CMake**:
   ```powershell
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
     -DCMAKE_PREFIX_PATH="C:/Qt/6.11.3/msvc2022_64" `
     -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
     -DVCPKG_TARGET_TRIPLET=x64-windows `
     -DVCPKG_APPLOCAL_DEPS=OFF
   ```

5. **Build the project**:
   ```powershell
   cmake --build build --config Release
   ```

6. **Install the pinned gate tools and the hooks** (CI installs the same `requirements-gates.txt`,
   so clang-format, lizard and pre-commit are the same versions locally and in CI):
   ```powershell
   python -m venv .venv
   .venv\Scripts\python -m pip install -r requirements-gates.txt
   .venv\Scripts\pre-commit install --install-hooks
   .venv\Scripts\pre-commit install --hook-type pre-push
   ```

## How to Contribute

### A good first change

Small tasks for a start carry the label
[good first issue](https://github.com/RandyNorthrup/S.A.K.-Utility/labels/good%20first%20issue). The sub-issues of
[#24 (tests)](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/24) are good places to start as well. Each says what
to do and when it is done. Write a comment on the issue before you begin, so two people do not do the same work.

Testing on a real PC, a clear bug report and a correction in the documents help just as much as code.

### Reporting Bugs

1. Check if the bug is already reported in [Issues](https://github.com/RandyNorthrup/S.A.K.-Utility/issues)
2. If not, create a new issue with:
   - Clear, descriptive title
   - Steps to reproduce
   - Expected behavior
   - Actual behavior
   - Screenshots (if applicable)
   - System information (Windows version, etc.)

### Suggesting Enhancements

1. Check existing [Issues](https://github.com/RandyNorthrup/S.A.K.-Utility/issues) and [Discussions](https://github.com/RandyNorthrup/S.A.K.-Utility/discussions)
2. Create a new issue with:
   - Clear description of the enhancement
   - Use cases and benefits
   - Potential implementation approach

### Contributing Code

1. **Create a branch** for your feature/fix:
   ```powershell
   git checkout -b feature/your-feature-name
   ```

2. **Make your changes** following our [Coding Standards](#coding-standards)

3. **Test your changes** thoroughly

4. **Commit your changes**:
   ```powershell
   git add .
   git commit -s -m "feat: Add awesome feature"
   ```

   `-s` adds your [sign-off](#sign-off-your-commits).

   Use conventional commit messages:
   - `feat:` - New feature
   - `fix:` - Bug fix
   - `docs:` - Documentation changes
   - `style:` - Code style changes (formatting, etc.)
   - `refactor:` - Code refactoring
   - `test:` - Adding or updating tests
   - `chore:` - Maintenance tasks

5. **Push to your fork**:
   ```powershell
   git push origin feature/your-feature-name
   ```

6. **Create a Pull Request** on GitHub

## Sign off your commits

Every commit needs this line at the end of its message, with your own name and email:

```text
Signed-off-by: Your Name <you@example.com>
```

`git commit -s` adds it. With it you state the [Developer Certificate of Origin](https://developercertificate.org/): in
short, that you wrote the change or may pass it on, and that it may be published under this project's
[license](LICENSE). You keep the copyright to your work.

Forgot it? `git commit --amend -s` adds it to the last commit, `git rebase --signoff dev` to all commits of your branch.

This applies to every change from version 0.10.1 on, including the maintainer's own.

## Coding Standards

### C++ Style Guide

#### General Principles
- **C++23 Standard**: Use modern C++ features
- **Qt Conventions**: Follow Qt naming and patterns
- **RAII**: Always manage resources properly
- **Const Correctness**: Use `const` wherever applicable
- **Type Safety**: Avoid C-style casts

#### Naming Conventions

```cpp
// Classes, structs, enums: PascalCase
class AppInstallationPanel : public QWidget { };

// Functions/Methods: camelCase
void updateTableView();

// Private Members: m_ prefix + snake_case
QTableView* m_table_view;
QString m_current_path;

// Local variables: snake_case
QString file_path = getPath();
int item_count = 0;

// Constants: k prefix + PascalCase
constexpr int kMaxThreads = 8;

// Enum values: PascalCase
enum class InstallStatus {
    Pending,
    InProgress,
    Completed,
    Failed
};
```

#### File Organization

```cpp
// Header file (example.h)
#pragma once

#include "sak/types.h"      // Project headers first
#include <QWidget>           // Qt headers second
#include <vector>            // STL headers last

namespace sak {

class Example : public QWidget {
    Q_OBJECT

public:
    explicit Example(QWidget* parent = nullptr);
    ~Example() override;

Q_SIGNALS:
    void dataChanged();

private Q_SLOTS:
    void onButtonClicked();

private:
    void setupUi();
    void setupConnections();

    QWidget* m_widget;
};

} // namespace sak
```

#### Code Formatting
- **Indentation**: 4 spaces (no tabs)
- **Line Length**: 100 characters maximum
- **Braces**: Opening brace on same line
- **Spacing**: Space after keywords, around operators

```cpp
// Good
if (condition) {
    doSomething();
} else {
    doSomethingElse();
}

// Bad
if(condition)
{
    doSomething();
}
else{doSomethingElse();}
```

#### Qt-Specific Guidelines

```cpp
// Use Q_EMIT instead of emit (QT_NO_KEYWORDS)
Q_EMIT dataChanged();

// Use Q_SIGNALS and Q_SLOTS
Q_SIGNALS:
    void finished();

private Q_SLOTS:
    void onTimeout();

// Prefer Qt containers for Qt code
QList<QString> items;
QVector<int> values;

// Use Qt's parent-child memory management
auto* widget = new QWidget(this);  // 'this' manages lifetime
```

### Code Quality Rules

The tool rows below are NOT aspirational. Each names its tier (see [AGENTS.md](AGENTS.md), "The gate"): T1 is a pre-commit hook that rejects the commit, T2 runs whole-tree in CI on every push to `dev`, T4 runs nightly or on demand. The full table, with the hook that enforces each rule, is in [docs/CODING_STANDARDS.md](docs/CODING_STANDARDS.md).

| Rule | Target | Enforced By |
|---|---|---|
| Function length | <=70 lines in C++ and JavaScript | `lizard-complexity` -- T1 changed files, T2 whole tree |
| Cyclomatic complexity | CCN <=10 in C++ and JavaScript | `lizard-complexity` -- T1 changed files, T2 whole tree |
| Magic numbers | Named `constexpr` constants | `magic-numbers` -- T2 whole tree |
| Line length | <=100 columns | `clang-format` -- T1 changed files, T2 whole tree |
| Copyright and license | Both lines at the top of each source file; `python scripts/license_headers.py --fix` adds them | `license-headers` -- T1 changed files, T2 whole tree |
| Dead source functions | No unique unreferenced definition in `src/*.cpp` | `dead-code` -- T4 whole tree |
| Naming | Case conventions (snake_case locals, `k` prefix for constants, `m_` members) | `readability-identifier-naming`, held by the clang-tidy ratchet (`scripts/clang_tidy_baseline.txt`) -- T2 for changed files, T4 for all. NOT enforced: "no abbreviations, no single-letter vars" -- `readability-identifier-length` is deliberately disabled (`.clang-tidy:142`, reason at line 102: it flags idiomatic `i`, `x`, `id`), so short names are a review convention, not a gate |
| Nesting depth | <=3 levels | Code review (Lizard measures complexity, not nesting depth) |
| Assertions | Meaningful preconditions/postconditions | Code review |
| `catch(...)` | Should have explanatory comment | Code review |

**Pre-submit checklist**:
```powershell
# T1 runs on every commit by itself (changed files only, under 60 s).

# The T2 twins of the CI push gates (whole tree; run before pushing a wide change)
pre-commit run --hook-stage manual secret-path-scan --all-files
pre-commit run --hook-stage manual magic-numbers --all-files
pre-commit run --hook-stage manual gui-style-tokens --all-files
pre-commit run --hook-stage manual gui-magic-numbers --all-files
pre-commit run --hook-stage manual gui-stylesheet-literals --all-files
pre-commit run --hook-stage manual logged-message-boxes --all-files
pre-commit run --hook-stage manual build-system-lint --all-files
pre-commit run --hook-stage manual error-message-uniqueness --all-files
pre-commit run --hook-stage manual third-party-licenses --all-files
powershell scripts/check_repository_hygiene.ps1

# T2 checks that need a current Release build
pre-commit run --hook-stage manual startup-budget --all-files
pre-commit run --hook-stage manual accessibility-runtime --all-files
pre-commit run --hook-stage manual test-skip-audit --all-files
pre-commit run --hook-stage manual windows-runtime-dependencies --all-files

# T3 (release bytes): package, smoke, readiness, signing, certification evidence
pre-commit run --hook-stage manual partition-release-claims --all-files
pre-commit run --hook-stage manual release-readiness --all-files
pre-commit run --hook-stage manual portable-release-smoke --all-files
pre-commit run --hook-stage manual portable-e2e-smoke --all-files
pre-commit run --hook-stage manual signed-release-verification --all-files

# T4 (minutes each): whole-tree cppcheck, dead code, clang-tidy, mutation, coverage
pre-commit run --hook-stage manual cppcheck-whole-project --all-files
pre-commit run --hook-stage manual dead-code --all-files
pre-commit run --hook-stage manual clang-tidy-ratchet --files <changed files>
pre-commit run --hook-stage manual mutation-catalog-integrity --all-files
pre-commit run --hook-stage manual coverage-ledger --all-files   # after a coverage build
```

`cppcheck-whole-project` is the one that catches what the per-commit `cppcheck` hook
structurally cannot: that hook checks the files YOUR commit changed, so a finding sitting in
a file nobody has touched stays invisible until somebody touches it -- and then it blocks
their commit for a defect they did not introduce. Its second pass re-enables cppcheck's
`unmatchedSuppression` to find `// cppcheck-suppress` comments that have gone dead, which is
worth knowing about: a suppression that matches nothing is silencing a check that is not
firing, and will keep silencing it after the next edit to that line makes it fire again.

### CMake Standards

```cmake
# Use modern CMake (3.28+)
cmake_minimum_required(VERSION 3.28 FATAL_ERROR)

# Product sources belong to the product library that owns them, compiled once and
# linked by the app, the helpers and the tests (never listed on a test target)
set(SAK_CORE_SOURCES
    src/core/file1.cpp
    src/core/file2.cpp
)
sak_add_product_library(sak_core ${SAK_CORE_SOURCES})

# Use target-based approach
target_include_directories(target_name
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include
)
```

## Testing

**New functionality comes with automated tests, in the same pull request.** A bug fix comes with a test that fails
without the fix. Run it once without your fix and say in the pull request that it failed. A change without tests is
merged only when a test is not possible, and the pull request says why.

### Running Tests

```powershell
# Build
cmake --build build --config Release

# Run all tests via CTest
ctest --test-dir build -C Release --output-on-failure

# Run a single test directly
.\build\Release\test_email_types.exe
```

### Writing Tests

- Create test files in `tests/unit/` (one per component)
- Use Qt Test framework (`QTest`) - not raw `assert()`
- Test both success and failure cases
- Include edge cases
- Verify cleanup (no leaks, proper RAII)

```cpp
#include <QTest>

class TestExample : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void testHappyPath();
    void testInvalidInput();
};

void TestExample::testHappyPath() {
    // Arrange, Act, Assert with QVERIFY / QCOMPARE
    QVERIFY(!result.isEmpty());
    QCOMPARE(result.size(), 3);
}

QTEST_MAIN(TestExample)
#include "test_example.moc"
```

## Accessibility and language

**Accessibility.** S.A.K. should be usable with the keyboard alone and with a screen reader.

- Every control has a name, a visible focus and a place in the tab order. Nothing is said by color alone.
- Text has a contrast of at least 4.5 to 1 in both themes (WCAG AA).
- A test walks through the main window and the dialogs it can build, and fails on a control without a name
  (`test_accessibility_audit`, and `--accessibility-audit` in CI). The other points are checked in the review.
- Pictures in the documents have a text that says what they show.
- No test with people who use a screen reader has been done yet. If you use one, your report helps a lot.

**Language.** The program and its documents are in US English only. There are no translations yet, and no way to load one.
To keep it possible, text a user sees is wrapped in `tr()`, and lists of names are sorted by the rules of the Windows
language (`QString::localeAwareCompare`).

## Pull Request Process

### Before Submitting

- [ ] Code follows style guidelines
- [ ] All tests pass
- [ ] New functionality has tests, and a bug fix has a test that fails without it
- [ ] Every document the change makes wrong is corrected
- [ ] Commit messages follow conventions, and every commit is signed off
- [ ] Commits are authored under your own name and email, never the maintainer's
- [ ] The pull request targets `dev`, and has no merge conflicts with it
- [ ] `VERSION` and the CHANGELOG's version headings are unchanged (release numbering is set at
      release time)
- [ ] Nothing claims a maintainer approval, ruling or sign-off that the maintainer has not given
      in writing in this repository
- [ ] Anything not actually run (real hardware, an elevated path, a real offline disk) is labeled
      unverified

AI-assisted contributions are welcome. If an AI agent helped, it must follow
[AGENTS.md](AGENTS.md), including its section on working for an outside contributor, and you are
responsible for checking what it claims.

### Review

GitHub fills in the [template](.github/PULL_REQUEST_TEMPLATE.md) when you open the pull request.
[docs/CODE_REVIEW.md](docs/CODE_REVIEW.md) says how the review works, what is checked and what a change needs to be
merged. Your change ships with the next release.

## Additional Resources

- [Qt Documentation](https://doc.qt.io/qt-6/)
- [CMake Documentation](https://cmake.org/documentation/)
- [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines)
- [Conventional Commits](https://www.conventionalcommits.org/)

## Recognition

The release notes name everyone whose change is in the release.

## Questions?

- Open a [Discussion](https://github.com/RandyNorthrup/S.A.K.-Utility/discussions)
- Create an [Issue](https://github.com/RandyNorthrup/S.A.K.-Utility/issues)
- Ask on [Discord](https://discord.gg/pMh2n9kSK3)

Thank you for contributing to S.A.K. Utility!
