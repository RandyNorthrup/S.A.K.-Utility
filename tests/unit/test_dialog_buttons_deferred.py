# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""What scripts/check_dialog_buttons_deferred.py catches, on a planted source tree."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile
import time
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / "scripts" / "check_dialog_buttons_deferred.py"
SPEC = importlib.util.spec_from_file_location("check_dialog_buttons_deferred", SCRIPT)
GATE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = GATE
SPEC.loader.exec_module(GATE)


class DialogButtonsDeferredTests(unittest.TestCase):
    def scan(self, source: str) -> list[dict[str, object]]:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            gui = root / "src" / "gui"
            gui.mkdir(parents=True)
            (gui / "panel.cpp").write_text(source, encoding="utf-8")
            return GATE.scan(root)

    def test_a_slot_that_opens_a_dialog_is_named(self) -> None:
        found = self.scan(
            "void Panel::setup() {\n"
            "    connect(m_button, &QPushButton::clicked, this, &Panel::onPress);\n"
            "}\n"
            "void Panel::onPress() {\n"
            "    QDialog dialog;\n"
            "    dialog.exec();\n"
            "}\n"
        )
        self.assertEqual(len(found), 1)
        self.assertEqual(found[0]["sender"], "m_button")
        self.assertEqual(found[0]["line"], 2)

    def test_a_queued_connection_is_fine(self) -> None:
        self.assertEqual(
            self.scan(
                "void Panel::setup() {\n"
                "    connect(m_button, &QPushButton::clicked, this, &Panel::onPress,\n"
                "            Qt::QueuedConnection);\n"
                "}\n"
                "void Panel::onPress() { QDialog d; d.exec(); }\n"
            ),
            [],
        )

    def test_a_lambda_that_opens_a_dialog_is_named(self) -> None:
        found = self.scan(
            "void Panel::setup() {\n"
            "    connect(m_button, &QToolButton::clicked, this, [this]() {\n"
            '        QMessageBox::warning(this, "t", "m");\n'
            "    });\n"
            "}\n"
        )
        self.assertEqual(len(found), 1)

    def test_a_dialog_a_few_calls_down_is_found(self) -> None:
        found = self.scan(
            "void Panel::setup() {\n"
            "    connect(m_action, &QAction::triggered, this, &Panel::onPress);\n"
            "}\n"
            "void Panel::onPress() { first(); }\n"
            "void Panel::first() { second(); }\n"
            "QString second() { return QFileDialog::getOpenFileName(); }\n"
        )
        self.assertEqual(len(found), 1)

    def test_a_press_that_opens_nothing_is_left_alone(self) -> None:
        self.assertEqual(
            self.scan(
                "void Panel::setup() {\n"
                "    connect(m_button, &QPushButton::clicked, this, &Panel::onPress);\n"
                "}\n"
                "void Panel::onPress() { refresh(); }\n"
                "void Panel::refresh() {}\n"
            ),
            [],
        )

    def test_a_comment_or_a_string_is_not_a_dialog(self) -> None:
        self.assertEqual(
            self.scan(
                "void Panel::setup() {\n"
                "    connect(m_button, &QPushButton::clicked, this, &Panel::onPress);\n"
                "}\n"
                "void Panel::onPress() {\n"
                "    // dialog.exec() used to be here\n"
                '    log("QMessageBox::warning");\n'
                "}\n"
            ),
            [],
        )

    def test_a_line_of_separators_is_read_at_once(self) -> None:
        # '*' and '&' are both a part of a type's name and what separates two of them. 24 of them
        # took the old pattern 4 s and each two more four times that (issue #116).
        started = time.monotonic()
        for line in ("a" + "&" * 5000 + "!", "&" + "\t&" * 5000 + "!", "&&" * 5000, "a&" * 5000):
            self.assertEqual(GATE.function_bodies(line + "\n"), {})
        self.assertLess(time.monotonic() - started, 5)

    def test_every_form_of_definition_is_found(self) -> None:
        source = (
            "const QHash<QString, int>& Panel::table(int a,\n"
            "                                        int b) const {\n"
            "}\n"
            "QString* make() {\n}\n"
            "main() {\n}\n"
            "sak::Panel::Panel() noexcept {\n}\n"
            "    indented() {\n}\n"
            "return value;\n"
        )
        self.assertEqual(sorted(GATE.function_bodies(source)), ["Panel", "main", "make", "table"])

    def test_another_signal_is_not_a_press(self) -> None:
        self.assertEqual(
            self.scan(
                "void Panel::setup() {\n"
                "    connect(m_box, &QComboBox::activated, this, &Panel::onPick);\n"
                "}\n"
                "void Panel::onPick() { QDialog d; d.exec(); }\n"
            ),
            [],
        )

    def test_a_dialog_in_a_subfolder_is_named(self) -> None:
        # src/gui/ai_chat and src/gui/web_host hold dialogs too: the walk goes into every subfolder,
        # and a press handler there is followed into a function defined in another folder.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            chat = root / "src" / "gui" / "ai_chat"
            chat.mkdir(parents=True)
            (chat / "settings.cpp").write_text(
                "void Settings::setup() {\n"
                "    connect(m_gear, &QToolButton::clicked, this, &Settings::onGear);\n"
                "}\n"
                "void Settings::onGear() {\n"
                "    openChatSettings();\n"
                "}\n",
                encoding="utf-8",
            )
            (root / "src" / "gui" / "panel.cpp").write_text(
                "void openChatSettings() {\n"
                "    QDialog dialog;\n"
                "    dialog.exec();\n"
                "}\n",
                encoding="utf-8",
            )
            found = GATE.scan(root)
        self.assertEqual(len(found), 1)
        self.assertEqual(Path(found[0]["path"]).name, "settings.cpp")
        self.assertEqual(found[0]["sender"], "m_gear")

    def test_this_tree_has_none(self) -> None:
        self.assertEqual(GATE.scan(SCRIPT.parents[1]), [])


if __name__ == "__main__":
    unittest.main()
