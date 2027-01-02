#!/usr/bin/env python3
"""SaveSync Hub Manager for Windows (PySide6)."""
from __future__ import annotations

import os
import sys
import urllib.error
import urllib.request
from PySide6.QtCore import QProcessEnvironment
from pathlib import Path

from PySide6.QtCore import QProcess, QTimer
from PySide6.QtWidgets import (
    QApplication, QCheckBox, QFileDialog, QFormLayout, QHBoxLayout, QLabel,
    QLineEdit, QMainWindow, QMessageBox, QPlainTextEdit, QPushButton,
    QSpinBox, QSplitter, QTableWidget, QTableWidgetItem, QVBoxLayout, QWidget,
)


class HubWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("SaveSync Hub Manager")
        self.resize(900, 650)
        self.process = QProcess(self)
        self.process.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        self.process.readyReadStandardOutput.connect(self.read_log)
        self.process.finished.connect(self.process_finished)
        self._build_ui()
        self.refresh_timer = QTimer(self)
        self.refresh_timer.timeout.connect(self.refresh_titles)
        self.refresh_timer.start(5000)
        self.update_state()

    def _build_ui(self):
        central = QWidget()
        outer = QVBoxLayout(central)
        form = QFormLayout()

        self.hub_script = QLineEdit(str(Path(__file__).resolve().parents[1] / "hub" / "hub.py"))
        browse_script = QPushButton("Browse…")
        browse_script.clicked.connect(self.choose_script)
        script_row = QHBoxLayout()
        script_row.addWidget(self.hub_script)
        script_row.addWidget(browse_script)
        form.addRow("Hub script", script_row)

        self.python = QLineEdit(sys.executable)
        browse_python = QPushButton("Browse…")
        browse_python.clicked.connect(self.choose_python)
        python_row = QHBoxLayout()
        python_row.addWidget(self.python)
        python_row.addWidget(browse_python)
        form.addRow("Python", python_row)

        self.root = QLineEdit(str(Path.home() / "SaveSyncHub"))
        browse_root = QPushButton("Browse…")
        browse_root.clicked.connect(self.choose_root)
        root_row = QHBoxLayout()
        root_row.addWidget(self.root)
        root_row.addWidget(browse_root)
        form.addRow("Save data directory", root_row)

        self.host = QLineEdit("0.0.0.0")
        form.addRow("Bind address", self.host)
        self.port = QSpinBox()
        self.port.setRange(1, 65535)
        self.port.setValue(8484)
        form.addRow("Port", self.port)
        self.token = QLineEdit()
        self.token.setEchoMode(QLineEdit.EchoMode.Password)
        self.token.setPlaceholderText("Required unless no-auth is enabled")
        form.addRow("Authentication token", self.token)
        self.no_auth = QCheckBox("Disable authentication (testing on a trusted network only)")
        form.addRow("", self.no_auth)
        outer.addLayout(form)

        controls = QHBoxLayout()
        self.start_button = QPushButton("Start hub")
        self.start_button.clicked.connect(self.start_hub)
        self.stop_button = QPushButton("Stop hub")
        self.stop_button.clicked.connect(self.stop_hub)
        self.check_button = QPushButton("Check connection")
        self.check_button.clicked.connect(self.check_connection)
        self.folder_button = QPushButton("Open data folder")
        self.folder_button.clicked.connect(self.open_root)
        for button in (self.start_button, self.stop_button, self.check_button, self.folder_button):
            controls.addWidget(button)
        outer.addLayout(controls)

        self.status = QLabel("Stopped")
        outer.addWidget(self.status)
        self.titles = QTableWidget(0, 2)
        self.titles.setHorizontalHeaderLabels(["Title / profile key", "Latest version"])
        self.titles.horizontalHeader().setStretchLastSection(True)
        outer.addWidget(QLabel("Synchronized titles"))
        outer.addWidget(self.titles, 2)

        outer.addWidget(QLabel("Hub output"))
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(2000)
        outer.addWidget(self.log, 1)
        self.setCentralWidget(central)

    def choose_script(self):
        path, _ = QFileDialog.getOpenFileName(self, "Select hub.py", "", "Python files (*.py)")
        if path:
            self.hub_script.setText(path)

    def choose_python(self):
        path, _ = QFileDialog.getOpenFileName(self, "Select Python", "", "Programs (*.exe);;All files (*)")
        if path:
            self.python.setText(path)

    def choose_root(self):
        path = QFileDialog.getExistingDirectory(self, "Select save data directory", self.root.text())
        if path:
            self.root.setText(path)

    def start_hub(self):
        if self.process.state() != QProcess.ProcessState.NotRunning:
            return
        script = Path(self.hub_script.text()).expanduser()
        interpreter = self.python.text().strip()
        if not script.is_file():
            QMessageBox.warning(self, "Hub script missing", f"Cannot find hub script:\n{script}")
            return
        if not interpreter:
            QMessageBox.warning(self, "Python missing", "Select a Python interpreter.")
            return
        if not self.no_auth.isChecked() and not self.token.text():
            QMessageBox.warning(self, "Token required", "Enter an authentication token or explicitly enable no-auth.")
            return
        Path(self.root.text()).expanduser().mkdir(parents=True, exist_ok=True)
        args = [str(script), "--root", str(Path(self.root.text()).expanduser()),
                "--host", self.host.text().strip(), "--port", str(self.port.value())]
        env = QProcessEnvironment.systemEnvironment()
        if self.no_auth.isChecked():
            args.append("--no-auth")
        else:
            # hub.py already reads SAVESYNC_TOKEN; avoid exposing the secret in argv.
            env.insert("SAVESYNC_TOKEN", self.token.text())
        self.process.setProcessEnvironment(env)
        self.process.setWorkingDirectory(str(script.parent))
        self.process.start(interpreter, args)
        if not self.process.waitForStarted(3000):
            QMessageBox.critical(self, "Could not start hub", self.process.errorString())
        self.update_state()

    def stop_hub(self):
        if self.process.state() == QProcess.ProcessState.NotRunning:
            return
        self.process.terminate()
        if not self.process.waitForFinished(3000):
            self.process.kill()
            self.process.waitForFinished(2000)
        self.update_state()

    def process_finished(self, *_):
        self.update_state()
        self.refresh_titles()

    def read_log(self):
        data = bytes(self.process.readAllStandardOutput()).decode(errors="replace")
        if data:
            self.log.appendPlainText(data.rstrip())

    def update_state(self):
        running = self.process.state() != QProcess.ProcessState.NotRunning
        self.status.setText("Running" if running else "Stopped")
        self.start_button.setEnabled(not running)
        self.stop_button.setEnabled(running)

    def request_titles(self):
        scheme = "http"
        url = f"{scheme}://127.0.0.1:{self.port.value()}/v1/titles"
        req = urllib.request.Request(url)
        if not self.no_auth.isChecked():
            req.add_header("Authorization", "Bearer " + self.token.text())
        with urllib.request.urlopen(req, timeout=2) as response:
            return response.read().decode("utf-8")

    def refresh_titles(self):
        if self.process.state() == QProcess.ProcessState.NotRunning:
            return
        try:
            lines = self.request_titles().splitlines()
        except (OSError, urllib.error.URLError, urllib.error.HTTPError):
            return
        rows = []
        for line in lines:
            parts = line.rsplit(" ", 1)
            if len(parts) == 2 and parts[1].isdigit():
                rows.append(parts)
        self.titles.setRowCount(len(rows))
        for row, (key, version) in enumerate(rows):
            self.titles.setItem(row, 0, QTableWidgetItem(key))
            self.titles.setItem(row, 1, QTableWidgetItem(version))

    def check_connection(self):
        try:
            titles = self.request_titles()
            count = sum(1 for line in titles.splitlines() if line.strip())
            QMessageBox.information(self, "Connection successful", f"Hub responded successfully.\nTitles found: {count}")
            self.refresh_titles()
        except Exception as exc:
            QMessageBox.warning(self, "Connection failed", str(exc))

    def open_root(self):
        path = Path(self.root.text()).expanduser()
        path.mkdir(parents=True, exist_ok=True)
        if sys.platform == "win32":
            os.startfile(str(path))
        else:
            QMessageBox.information(self, "Data folder", str(path))

    def closeEvent(self, event):
        if self.process.state() != QProcess.ProcessState.NotRunning:
            answer = QMessageBox.question(self, "Hub is running", "Stop the hub before closing?")
            if answer == QMessageBox.StandardButton.Yes:
                self.stop_hub()
            else:
                event.ignore()
                return
        event.accept()


def main():
    app = QApplication(sys.argv)
    window = HubWindow()
    window.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
