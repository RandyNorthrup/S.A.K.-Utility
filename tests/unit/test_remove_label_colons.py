# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Tests for scripts/remove_label_colons.py: the label classifier's tricky cases and an --apply
round trip that must change only the colons, byte for byte, and change nothing a second time."""

import contextlib
import importlib.util
import io
import sys
import tempfile
import unittest
from pathlib import Path


PROJECT_ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = PROJECT_ROOT / "scripts" / "remove_label_colons.py"
SPEC = importlib.util.spec_from_file_location("sak_remove_label_colons", MODULE_PATH)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"Could not load {MODULE_PATH}")
TOOL = importlib.util.module_from_spec(SPEC)
# dataclasses looks its module up in sys.modules while the module is still loading.
sys.modules[SPEC.name] = TOOL
SPEC.loader.exec_module(TOOL)


def labels_in(code: str, header: str = "", helpers: dict | None = None) -> list[str]:
    """The label texts the tool would change in one C++ snippet."""
    findings = TOOL.find_cpp_labels("src/gui/sample.cpp", code, helpers or {}, header)
    return [finding.before for finding in findings]


def run_tool(*argv: str) -> str:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        code = TOOL.main(list(argv))
    if code != 0:
        raise AssertionError(f"tool exited {code}: {out.getvalue()}")
    return out.getvalue()


class ClassifyTextTests(unittest.TestCase):
    def test_labels(self) -> None:
        for text in ("Name:", "Name: ", "Duration (min):", "Ticket #:", "IP Address:", "OS:",
                     "Max preview file size:"):
            with self.subTest(text=text):
                self.assertIsNone(TOOL.classify_text(text))

    def test_exclusions(self) -> None:
        cases = {
            "Name": "no trailing colon",
            ":": "nothing before the colon",
            "Line one\\nLine two:": "multi-line text",
            "<b>Name</b>:": "rich text",
            "Size %1:": "format string",
            "Size {}:": "format string",
            "https:": "URL scheme or lower-case key",
            "data:": "URL scheme or lower-case key",
            "C:": "drive letter or device path",
            "C:\\\\": "no trailing colon",
            "\\\\\\\\.\\\\D:": "drive letter or device path",
            "Starts at 12:30:": "time or ratio",
            "Aspect 16:9:": "time or ratio",
            "key:value:": "key:value data (more than one colon)",
            "Note: see below:": "key:value data (more than one colon)",
            "Ctrl+S:": "keyboard hint",
            "Press F5:": "keyboard hint",
            "Files are copied. Choose a target:": "sentence",
            "Select the adapter to apply the backup settings to:": "sentence (too many words for a label)",
        }
        for text, reason in cases.items():
            with self.subTest(text=text):
                self.assertEqual(TOOL.classify_text(text), reason)

    def test_remove_colon(self) -> None:
        self.assertEqual(TOOL.remove_colon("Name:"), "Name")
        self.assertEqual(TOOL.remove_colon("Name: "), "Name")
        self.assertEqual(TOOL.remove_colon("Size :"), "Size")


class ClassifySinkTests(unittest.TestCase):
    def test_sinks(self) -> None:
        self.assertEqual(TOOL.classify_sink("QLabel", 0, 2, False, {}), "QLabel")
        self.assertEqual(TOOL.classify_sink("addRow", 0, 2, False, {}), "addRow")
        self.assertIsNone(TOOL.classify_sink("addRow", 0, 1, False, {}))
        self.assertIsNone(TOOL.classify_sink("addRow", 1, 2, False, {}))
        self.assertEqual(TOOL.classify_sink("insertRow", 1, 3, False, {}), "insertRow")
        self.assertIsNone(TOOL.classify_sink("insertRow", 0, 3, False, {}))
        self.assertEqual(TOOL.classify_sink("setText", 0, 1, True, {}), "label setText")
        self.assertIsNone(TOOL.classify_sink("setText", 0, 1, False, {}))
        self.assertEqual(TOOL.classify_sink("row", 1, 3, False, {"row": 1}), "helper row")
        self.assertIsNone(TOOL.classify_sink("row", 0, 3, False, {"row": 1}))

    def test_input_dialog_prompts_and_check_boxes(self) -> None:
        # Coordinator ruling 2026-11-22: an input-dialog prompt and a check box's caption are label
        # text under owner rule 12.
        for method in ("getText", "getItem", "getInt", "getDouble", "getMultiLineText"):
            with self.subTest(method=method):
                self.assertEqual(TOOL.classify_sink(method, 2, 4, False, {}, "QInputDialog"),
                                 f"QInputDialog {method}")
                self.assertIsNone(TOOL.classify_sink(method, 1, 4, False, {}, "QInputDialog"))
                self.assertIsNone(TOOL.classify_sink(method, 2, 4, False, {}, "m_source"))
        self.assertEqual(TOOL.classify_sink("QCheckBox", 0, 2, False, {}), "QCheckBox")
        self.assertIsNone(TOOL.classify_sink("QCheckBox", 1, 2, False, {}))
        self.assertEqual(TOOL.classify_sink("setText", 0, 1, False, {}, "m_box", True),
                         "check box setText")
        self.assertIsNone(TOOL.classify_sink("setText", 0, 2, False, {}, "m_box", True))

    def test_never_label_calls_win_over_helpers(self) -> None:
        for method in ("setToolTip", "logInfo", "information", "QRadioButton", "addAction",
                       "setPlaceholderText", "setWindowTitle", "showMessage", "setStyleSheet"):
            with self.subTest(method=method):
                self.assertIsNone(TOOL.classify_sink(method, 0, 1, True, {method: 0}))


class CppScanTests(unittest.TestCase):
    def test_positive_cases(self) -> None:
        code = "\n".join([
            'void f() {',
            '    auto* a = new QLabel(tr("Name:"), this);',
            '    form->addRow(tr("Drive:"), combo);',
            '    status_label->setText(tr("Status:"));',
            '    layout->addRow(QStringLiteral("Mode:"), widgets->mode);',
            '    layout->addRow("Bare:", edit);',
            '    auto* b = new QLabel(QObject::tr("Context:"), panel);',
            '    QLabel caption(tr("Caption:"));',
            '    form->insertRow(0, tr("Row:"), edit);',
            '    auto* c = new QLabel(tr("Trailing: "), this);',
            '    auto* d = new QLabel(QCoreApplication::translate("Ctx", "Translated:"));',
            '    form->addRow(dedupTr("Helper wrapped:"), edit);',
            '    auto* e = new QLabel(',
            '        tr("Split across"',
            '           " lines:"),',
            '        this);',
            '}',
        ])
        self.assertEqual(labels_in(code), ["Name:", "Drive:", "Status:", "Mode:", "Bare:",
                                           "Context:", "Caption:", "Row:", "Trailing: ",
                                           "Translated:", "Helper wrapped:",
                                           "Split across lines:"])

    def test_input_dialog_prompts_and_check_boxes(self) -> None:
        code = "\n".join([
            'void W::f() {',
            '    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name:"),',
            '                                               QLineEdit::Normal, old, &ok);',
            '    QInputDialog::getItem(this, tr("Save"), tr("Save as:"), formats, 0, false, &ok);',
            '    QInputDialog::getInt(this, tr("Merge"), tr("Partition number:"), 1, 1, 128);',
            '    QInputDialog::getDouble(this, tr("Size"), QStringLiteral("Size in GB:"), 1.0);',
            '    QInputDialog::getMultiLineText(this, tr("Notes"), tr("Notes:"));',
            '    auto* range = new QCheckBox(tr("Date range:"), this);',
            '    QCheckBox limit(tr("Limit file size:"));',
            '    m_warnCheck->setText(tr("Warn above:"));',
            '    m_include_chk->setText(tr("Include:"));',
            '}',
        ])
        header = "class W {\n    QCheckBox* m_warnCheck = nullptr;\n};"
        self.assertEqual(labels_in(code, header),
                         ["New name:", "Save as:", "Partition number:", "Size in GB:", "Notes:",
                          "Date range:", "Limit file size:", "Warn above:", "Include:"])
        findings = TOOL.find_cpp_labels("src/gui/sample.cpp", code, {}, header)
        self.assertEqual(sorted({finding.sink for finding in findings}),
                         ["QCheckBox", "QInputDialog getDouble", "QInputDialog getInt",
                          "QInputDialog getItem", "QInputDialog getMultiLineText",
                          "QInputDialog getText", "check box setText"])

    def test_member_declared_as_label_in_header(self) -> None:
        code = 'void W::f() {\n    m_value->setText(tr("Value:"));\n    m_edit->setText(tr("Path:"));\n}'
        header = "class W {\n    QLabel* m_value = nullptr;\n    QLineEdit* m_edit = nullptr;\n};"
        self.assertEqual(labels_in(code, header), ["Value:"])

    def test_lambda_helper(self) -> None:
        code = "\n".join([
            'void f() {',
            '    const auto add_info_row = [&](int row, const QString& label_text, QLabel*& out) {',
            '        grid->addWidget(new QLabel(label_text, this), row, 0);',
            '    };',
            '    add_info_row(0, tr("CPU:"), m_cpu);',
            '    add_info_row(tr("Wrong index:"), 1, m_cpu);',
            '    auto make_row = [&](const QString& label, const QString& prefill) {',
            '        form->addRow(label, new QLineEdit(prefill));',
            '    };',
            '    make_row(tr("Gateway:"), QStringLiteral("192.168.1.1:"));',
            '}',
        ])
        self.assertEqual(labels_in(code), ["CPU:", "Gateway:"])

    def test_global_helper(self) -> None:
        code = 'void f() {\n    auto* w = sak::InfoButton::createInfoLabel("Buffer size:", "info:", this);\n}'
        self.assertEqual(labels_in(code, helpers={"createInfoLabel": 0}), ["Buffer size:"])
        definition = "\n".join([
            'QWidget* InfoButton::createInfoLabel(const QString& label_text,',
            '                                     const QString& info_text, QWidget* parent) {',
            '    auto* label = new QLabel(label_text, container);',
            '    return container;',
            '}',
        ])
        self.assertEqual(TOOL.helper_sinks_in(definition)[1], {"createInfoLabel": 0})

    def test_a_widget_setter_is_not_a_helper(self) -> None:
        # Seen on v094-l15-busy: a chip's setText forwards to its label, and a message box's
        # setText in another file was then read as a label.
        definition = "\n".join([
            'void StatusChip::setText(const QString& text) {',
            '    m_label->setText(text);',
            '}',
            'void StatusChip::addRow(const QString& text, QWidget* field) {',
            '    m_form->addRow(text, field);',
            '}',
        ])
        self.assertEqual(TOOL.helper_sinks_in(definition)[1], {})
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "src" / "gui").mkdir(parents=True)
            (root / "src" / "gui" / "chip.cpp").write_text(definition + "\n")
            (root / "src" / "gui" / "log.cpp").write_text(
                'void f() {\n    QMessageBox msg_box(this);\n'
                '    msg_box.setText(tr("Complete restore operation log:"));\n}\n')
            self.assertEqual(run_tool("--tsv", "--root", tmp), "#scanned\t2\n")

    def test_exclusions(self) -> None:
        code = "\n".join([
            'void f() {',
            '    sak::logInfo("Path:");',
            '    logWarning(QStringLiteral("Failed:"));',
            '    qDebug() << "Value:";',
            '    QMessageBox::information(this, tr("Title"), tr("Path:"));',
            '    QInputDialog::getText(this, tr("Rename:"), tr("New name"));',
            '    QInputDialog::getText(this, tr("Rename"), tr("Name %1:").arg(n));',
            '    m_source.getText(this, tr("Rename"), tr("Not a dialog:"));',
            '    auto* radio = new QRadioButton(tr("Option:"), this);',
            '    m_box->setText(tr("Not a check box:"));',
            '    button->setToolTip(tr("Path:"));',
            '    edit->setPlaceholderText(tr("Path:"));',
            '    setWindowTitle(tr("Properties:"));',
            '    statusBar()->showMessage(tr("Ready:"));',
            '    auto* g = new QLabel(tr("Size %1:").arg(size), this);',
            '    auto* h = new QLabel(tr("Size:") + suffix, this);',
            '    auto* i = new QLabel(tr("Note: files are copied in place."), this);',
            '    auto* j = new QLabel(QStringLiteral("https:"), this);',
            '    auto* k = new QLabel(QStringLiteral("C:"), this);',
            '    auto* l = new QLabel(tr("Starts at 12:30:"), this);',
            '    auto* m = new QLabel(tr("Ctrl+S:"), this);',
            '    auto* n = new QLabel(tr("Press F5:"), this);',
            '    auto* o = new QLabel(tr("<b>Name</b>:"), this);',
            '    auto* p = new QLabel(tr("Line one\\nLine two:"), this);',
            '    setStyleSheet(QStringLiteral("QLabel:"));',
            '    static const QRegularExpression re(QStringLiteral("^\\\\w+:"));',
            '    map.insert(QStringLiteral("Name:"), value);',
            '    m_edit->setText(tr("Path:"));',
            '    auto* q = new QCheckBox(tr("Date range: %1").arg(range), this);',
            '    menu->addAction(tr("Custom Patterns:"));',
            '    form->addRow(tr("Single:"));',
            '    // auto* r = new QLabel(tr("Commented:"), this);',
            '    /* auto* s = new QLabel(tr("Block comment:"), this); */',
            '    const char* raw = R"(new QLabel(tr("Raw:")))";',
            '    if (text.startsWith(QStringLiteral("Name:"))) {}',
            '    auto* t = new QLabel(tr("Files are copied. Choose a target:"), this);',
            '}',
        ])
        self.assertEqual(labels_in(code), [])

    def test_review_list_names_radio_buttons_only(self) -> None:
        # Prompts and check boxes are labels since the 2026-11-22 ruling: found, not for review.
        code = "\n".join([
            'void f() {',
            '    QInputDialog::getText(this, tr("Rename"), tr("New name:"));',
            '    auto* q = new QCheckBox(tr("Date range:"), this);',
            '    auto* r = new QRadioButton(tr("Option:"), this);',
            '}',
        ])
        excluded: list = []
        findings = TOOL.find_cpp_labels("src/gui/s.cpp", code, {}, "", excluded)
        self.assertEqual([f.before for f in findings], ["New name:", "Date range:"])
        self.assertEqual([item[2] for item in excluded], ["Option:"])
        self.assertTrue(excluded[0][3].endswith("(review)"))

    def test_ui_labels(self) -> None:
        ui = "\n".join([
            '<ui version="4.0">',
            ' <widget class="QDialog" name="Dialog">',
            '  <property name="windowTitle"><string>Title:</string></property>',
            '  <layout class="QFormLayout" name="form">',
            '   <item row="0" column="0">',
            '    <widget class="QLabel" name="pathLabel">',
            '     <property name="text">',
            '      <string>Path:</string>',
            '     </property>',
            '    </widget>',
            '   </item>',
            '   <item row="0" column="1">',
            '    <widget class="QLineEdit" name="pathEdit">',
            '     <property name="text"><string>C:</string></property>',
            '    </widget>',
            '   </item>',
            '   <item row="1" column="0">',
            '    <widget class="QCheckBox" name="check">',
            '     <property name="text"><string>Option:</string></property>',
            '    </widget>',
            '   </item>',
            '   <item row="2" column="0">',
            '    <widget class="QLabel" name="note"><property name="text">' +
            '<string>Time 12:30:</string></property></widget>',
            '   </item>',
            '  </layout>',
            ' </widget>',
            '</ui>',
        ])
        findings = TOOL.find_ui_labels("src/gui/dialog.ui", ui)
        self.assertEqual([(f.line, f.before, f.after, f.sink) for f in findings],
                         [(8, "Path:", "Path", "ui QLabel"),
                          (19, "Option:", "Option", "ui QCheckBox")])


class ApplyRoundTripTests(unittest.TestCase):
    def test_apply_changes_only_the_colons_and_is_idempotent(self) -> None:
        cpp = (
            "\ufeff// Gr\u00f6\u00dfe: a comment that stays\r\n"
            "void f() {\r\n"
            "    form->addRow(tr(\"Gr\u00f6\u00dfe:\"), edit);\r\n"
            "    auto* a = new QLabel(tr(\"Name: \"), this);\r\n"
            "    auto* b = new QLabel(tr(\"Split \"\r\n"
            "                            \"label:\"), this);\r\n"
            "    sak::logInfo(\"Path:\");\r\n"
            "}\r\n"
        )
        expected = cpp.replace("Gr\u00f6\u00dfe:\"", "Gr\u00f6\u00dfe\"").replace(
            "Name: \"", "Name\"").replace("label:\"", "label\"")
        ui = ('<ui version="4.0">\n <widget class="QLabel" name="l">\n'
              '  <property name="text"><string>Path:</string></property>\n </widget>\n</ui>\n')
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "src" / "gui").mkdir(parents=True)
            (root / "tests" / "unit").mkdir(parents=True)
            source = root / "src" / "gui" / "a.cpp"
            source.write_bytes(cpp.encode("utf-8"))
            form = root / "src" / "gui" / "b.ui"
            form.write_bytes(ui.encode("utf-8"))
            test_file = root / "tests" / "unit" / "t.cpp"
            test_file.write_bytes(b'auto* a = new QLabel(tr("Test:"));\n')

            listing = run_tool("--root", tmp)
            self.assertIn('src/gui/a.cpp:3: "Gr\u00f6\u00dfe:" -> "Gr\u00f6\u00dfe"', listing)
            self.assertIn('src/gui/b.ui:3: "Path:" -> "Path"', listing)
            self.assertIn("4 label colon(s) in 2 file(s), 2 file(s) scanned.", listing)
            self.assertNotIn("Test:", listing)
            self.assertEqual(source.read_bytes(), cpp.encode("utf-8"), "a dry run writes nothing")

            run_tool("--apply", "--root", tmp)
            self.assertEqual(source.read_bytes(), expected.encode("utf-8"))
            self.assertEqual(form.read_bytes(), ui.replace("Path:", "Path").encode("utf-8"))
            self.assertEqual(test_file.read_bytes(), b'auto* a = new QLabel(tr("Test:"));\n')

            self.assertIn("0 label colon(s) in 0 file(s), 2 file(s) scanned.", run_tool("--root", tmp))
            run_tool("--apply", "--root", tmp)
            self.assertEqual(source.read_bytes(), expected.encode("utf-8"), "a second apply changes nothing")

    def test_tsv_and_file_scope(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "src" / "gui").mkdir(parents=True)
            (root / "src" / "gui" / "a.cpp").write_text('void f() { form->addRow(tr("Alpha:"), e); }\n')
            (root / "src" / "gui" / "b.cpp").write_text('void f() { form->addRow(tr("Beta:"), e); }\n')
            self.assertEqual(run_tool("--tsv", "--root", tmp),
                             "src/gui/a.cpp\tAlpha:\nsrc/gui/b.cpp\tBeta:\n#scanned\t2\n")
            self.assertEqual(run_tool("--tsv", "--root", tmp, "src/gui/b.cpp"),
                             "src/gui/b.cpp\tBeta:\n#scanned\t1\n")


if __name__ == "__main__":
    unittest.main()
