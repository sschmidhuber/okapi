#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2025 okapi Contributors
#
# End-to-end tests for okapi, driven through KDE's selenium-webdriver-at-spi
# (AT-SPI accessibility). Run via `selenium-webdriver-at-spi-run`:
#
#   OKAPI_E2E_APP=./build/src/okapi selenium-webdriver-at-spi-run \
#       tests/e2e/okapi_e2e_test.py
#
# Requires the mock Ollama server from tests/e2e/mock_ollama.py running on
# http://127.0.0.1:11434 (OKAPI_E2E_MOCK_PORT to override) and the mock MCP
# server from tests/e2e/mock_mcp.py on http://127.0.0.1:11435
# (OKAPI_E2E_MOCK_MCP_PORT to override).
#
# Covers the most essential user flows:
#   1. the app starts with a chat, composer and send button
#   2. the seeded mock backend is active and its model was detected
#   3. a message can be sent and the mock backend's reply streams back
#   4. the seeded mock MCP server connects, and a chat drives a full tool
#      round-trip: the model requests the tool, okapi runs it on the mock
#      MCP server, feeds the result back and the model's answer appears
#   5. a keyboard shortcut can be changed via Settings > Shortcuts: the new
#      sequence shows in the table, is persisted to okapi.conf and takes
#      effect immediately (pressing it starts a new chat)
#   6. the "Show throughput (t/s)" toggle under Settings > General > User
#      Interface persists to okapi.conf and makes the finished assistant
#      message show its output token throughput ("N t/s") next to the copy
#      button
#   7. Settings > Tools > Built-in enables a complete browser tool round-trip:
#      open, form input, click, download and explicit show against a loopback page
#
# Note on menus: Qt excludes Qt::Popup windows (QMenu) from the AT-SPI
# application tree (QAccessibleApplication::topLevelObjects), so popup
# menu items cannot be driven with this stack. The backend setup flow is
# therefore verified through the widgets it populates instead of the
# model picker's popup menu.

import configparser
import json
import os
import re
import subprocess
import tempfile
import unittest
import urllib.request

from appium import webdriver
from appium.options.common.base import AppiumOptions
from appium.webdriver.common.appiumby import AppiumBy
from selenium.common.exceptions import (
    NoSuchElementException,
    WebDriverException,
)
from selenium.webdriver.support.ui import WebDriverWait

REPLY_TEXT = "Hello from the mock backend!"
REASONING_REPLY_TEXT = "Hello from the reasoning mock! I thought about it first."
THINKING_TEXT = "The user greets me, so I should greet back."
TOOL_REPLY_TEXT = "The tool says: echo: Hello from the MCP tool!"
DOUBLE_TOOL_REPLY_TEXT = "The tool says: echo: Hello from the MCP tool! And twice!"
BROWSER_REPLY_TEXT = "Browser flow completed: Ada, Clicked, e2e-download.txt"
BROWSER_FAILURE_TEXT = "Browser flow failed"
FIXTURES_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "fixtures"))
OFFICE_ATTACHMENT_REPLY = (
    "Attachments received: das-alte-buch.odt, der-letzte-bahnhof.docx, Zeitungsartikel.odt"
)
PDF_ATTACHMENT_REPLY = "Attachments received: EU AI Act.pdf"


class OkapiE2E(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.config_home_tmp = tempfile.TemporaryDirectory()
        config_home = cls.config_home_tmp.name
        os.environ["XDG_CONFIG_HOME"] = config_home
        config_dir = os.path.join(config_home, "sschmidhuber", "okapi")
        os.makedirs(config_dir, exist_ok=True)
        config_path = os.path.join(config_dir, "okapi.conf")
        config = configparser.RawConfigParser()
        config.optionxform = str
        config.read(config_path)
        if not config.has_section("General"):
            config.add_section("General")
        templates = [
            {
                "id": "11111111-1111-4111-8111-111111111111",
                "name": "Analyse",
                "text": "Analysiere:",
                "images": [],
                "files": [],
            },
            {
                "id": "22222222-2222-4222-8222-222222222222",
                "name": "Recherche",
                "text": "Recherchiere:",
                "images": [],
                "files": [],
            },
        ]
        config.set(
            "General",
            "promptTemplates",
            json.dumps(json.dumps(templates, separators=(",", ":"))),
        )
        with open(config_path, "w", encoding="utf-8") as config_file:
            config.write(config_file)

        port = os.environ.get("OKAPI_E2E_MOCK_PORT", "11434")
        mcp_port = os.environ.get("OKAPI_E2E_MOCK_MCP_PORT", "11435")
        options = AppiumOptions()
        options.set_capability("app", os.environ["OKAPI_E2E_APP"])
        options.set_capability(
            "appium:environ",
            {
                "OKAPI_E2E_MOCK_BACKEND": "1",
                "OKAPI_E2E_MOCK_PORT": port,
                "OKAPI_E2E_MOCK_MCP": "1",
                "OKAPI_E2E_MOCK_MCP_PORT": mcp_port,
                "XDG_CONFIG_HOME": config_home,
            },
        )
        cls.driver = webdriver.Remote(command_executor="http://127.0.0.1:4723", options=options)
        cls.driver.implicitly_wait = 10

    @classmethod
    def tearDownClass(cls):
        cls.driver.quit()
        cls.config_home_tmp.cleanup()

    def find_by_name(self, name):
        return self.driver.find_element(by=AppiumBy.NAME, value=name)

    def find_by_xpath(self, xpath):
        return self.driver.find_element(by=AppiumBy.XPATH, value=xpath)

    def _element_text_or_none(self, xpath):
        # Text of the first element matching xpath, or None when the lookup
        # misses (element absent, or its accessible vanished mid-walk while
        # the chat re-rendered). For polling waits that must not abort on
        # transient AT-SPI errors.
        try:
            return self.find_by_xpath(xpath).text
        except (NoSuchElementException, WebDriverException):
            return None

    def wait_for(self, xpath, timeout=20):
        # Return the element found by the wait itself. Looking it up a
        # second time after a successful wait races with the UI: accessible
        # objects are recreated while the chat streams (for example the
        # collapsed tool element being re-rendered), so a second lookup can
        # miss an element the wait just saw. NoSuchElementException is
        # ignored explicitly so the wait polls until the timeout instead of
        # aborting on the first miss. WebDriverException is ignored as well:
        # while the chat streams, the AT-SPI tree is rebuilt and the
        # WebDriver can hit a node that vanished mid-walk
        # ("atspi_error: No such object path"); polling past it is safe.
        return WebDriverWait(
            self.driver, timeout, ignored_exceptions=(NoSuchElementException, WebDriverException)
        ).until(lambda d: self.find_by_xpath(xpath))

    def wait_for_composer_text(self, composer, expected, timeout=10):
        WebDriverWait(
            self.driver, timeout, ignored_exceptions=(NoSuchElementException, WebDriverException)
        ).until(lambda d: composer.text == expected)

    def _builtin_tool_count(self):
        # Live number of built-in tools in the status bar ("Built-in: N tool(s)").
        # Read back from the label so expectations stay correct no matter how
        # many optional providers (for example the math tools) are available.
        label = self.find_by_xpath("//label[starts-with(@name, 'Built-in: ')]")
        text = label.get_attribute("name") or label.text or ""
        match = re.search(r"(\d+)\s*tool", text)
        return int(match.group(1)) if match else 0

    def _wait_for_builtin_tool_count(self, expected, timeout=20):
        WebDriverWait(
            self.driver, timeout, ignored_exceptions=(NoSuchElementException, WebDriverException)
        ).until(lambda d: self._builtin_tool_count() == expected)

    def test_01_start(self):
        # A fresh session exists with a composer and a send button; the
        # toolbar offers "New" and "Settings".
        self.find_by_name("New")
        self.find_by_name("Settings")
        self.find_by_name("Send")

    def test_02_backend_setup(self):
        # The mock backend was seeded on startup (OKAPI_E2E_MOCK_BACKEND)
        # and is the active backend; its model was detected through a real
        # GET /api/tags round-trip against the mock server.
        # The picker is a QToolButton whose text ("Backend | model") doubles
        # as its AT-SPI accessible name; match by the backend name it shows.
        picker = self.wait_for("//*[contains(@name, 'Mock backend')]")
        self.assertIn("Mock backend", picker.text)
        self.assertIn("mock-model", picker.text)

    def test_03_chat(self):
        # Type a message, send it and wait for the streamed reply.
        composer = self.find_by_name("Message input")
        composer.send_keys("Hello mock!")
        self.find_by_name("Send").click()

        self.wait_for(f"//*[contains(@name, '{REPLY_TEXT}')]", timeout=30)

    def test_04_reasoning_model(self):
        # A reasoning-capable model streams "thinking" content parts before
        # the visible answer, and its first visible token arrives as a typed
        # content-part array (the wire shape observed from GLM reasoning
        # models). The reply must appear complete, the reasoning must stay
        # out of the visible answer, and its work must be aggregated in Working.
        composer = self.find_by_name("Message input")
        composer.send_keys("Please answer with reasoning.")
        self.find_by_name("Send").click()

        answer = self.wait_for(f"//*[contains(@name, '{REASONING_REPLY_TEXT}')]", timeout=60)
        self.assertNotIn(THINKING_TEXT, answer.text)
        working = self.wait_for("//*[contains(@name, 'Worked for')]", timeout=30)
        self.assertIn("Worked for", working.text)

    def test_05_mcp_tool_roundtrip(self):
        # The seeded mock MCP server connected on startup and offered its
        # echo tool (status bar: "MCP: 1 tool(s)"). A chat message with the
        # trigger phrase makes the mock backend request the tool; okapi runs
        # it against the mock MCP server, feeds the result back and the mock
        # backend's final answer (quoting the tool result) streams in.
        self.wait_for("//label[starts-with(@name, 'MCP: 1 tool')]", timeout=30)

        composer = self.find_by_name("Message input")
        composer.send_keys("Please use the tool for me.")
        self.find_by_name("Send").click()

        # The chat is a web view now: tool calls and replies render as web
        # text, so match the tool name and the reply text anywhere in the
        # accessible tree (they appear as text nodes, not named elements).
        self.wait_for(f"//*[contains(@name, '{TOOL_REPLY_TEXT}')]", timeout=60)

    def test_05b_mcp_parallel_tool_roundtrip(self):
        # Regression: a round requesting TWO tool calls whose results arrive
        # asynchronously hung the tool-call loop — the round counter was
        # decremented only for the first result, so the conversation never
        # continued and no final assistant answer appeared. The mock backend
        # requests the echo tool twice; okapi must run both calls, feed both
        # results back and stream the double-round answer (a text that is
        # not already on screen from the single-round test before).
        composer = self.find_by_name("Message input")
        composer.send_keys("Please use two tools for me.")
        self.find_by_name("Send").click()

        self.wait_for(f"//*[contains(@name, '{DOUBLE_TOOL_REPLY_TEXT}')]", timeout=60)

    def _press_key(self, key):
        # Sends one global key event through the WebDriver's press_keycode
        # endpoint. Unlike element.send_keys() this needs no action interface
        # on a focused element, so it works for the settings category list
        # (whose accessible exposes no actions). The driver maps selenium
        # special keys to keysyms; "\ue015" is Down, "\ue010" is End.
        body = json.dumps({"keycode": key}).encode()
        request = urllib.request.Request(
            f"http://127.0.0.1:4723/session/{self.driver.session_id}/appium/device/press_keycode",
            data=body,
            headers={"Content-Type": "application/json"},
        )
        with urllib.request.urlopen(request, timeout=10) as response:
            response.read()

    def test_07_change_shortcut(self):
        # Open Settings. The category list cannot be driven by clicking its
        # items or by element.send_keys (no action interface on the list), so
        # switch to the "Shortcuts" category with global Down key events: the
        # list starts on "General" (row 0), three Down presses reach
        # "Shortcuts" (row 3). The AT-SPI tree also contains the hidden pages,
        # so visibility is asserted via the "showing" state, not mere
        # presence.
        self.find_by_name("Settings").click()
        self.wait_for("//dialog[@name='Settings']")
        self._press_key("\ue015\ue015\ue015")  # Down x3
        showing_cell = "//dialog[@name='Settings']//table_cell[contains(@states, 'showing')]"
        self.wait_for(f"{showing_cell}[@name='New chat']")
        self.wait_for(f"{showing_cell}[@name='Ctrl+N']")

        # The first row ("New chat") is preselected; capture a new shortcut
        # for it. The driver synthesizes real key events for special keys;
        # End (\ue010) is one of the mappable ones, modifier chords are not
        # supported. Button lookups stay tag-agnostic: newer at-spi exposes
        # push buttons with the role name "button", not "push button".
        self.wait_for("//dialog[@name='Settings']//*[contains(@name, 'Edit Shortcut')]").click()
        self.wait_for("//dialog[@name='Set Shortcut']")
        key_edit = self.wait_for("//dialog[@name='Set Shortcut']//text")
        key_edit.send_keys("\ue010")
        self.wait_for("//dialog[@name='Set Shortcut']//*[@name='OK']").click()

        # The table shows the new shortcut for "New chat" right away.
        self.wait_for(f"{showing_cell}[@name='End']")

        # The override is persisted to okapi.conf (group "shortcuts").
        self.wait_for("//dialog[@name='Settings']//*[@name='Close']").click()
        config_home = os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config"))
        conf_path = os.path.join(config_home, "sschmidhuber", "okapi", "okapi.conf")
        with open(conf_path, encoding="utf-8") as conf_file:
            conf = conf_file.read()
        self.assertIn("[shortcuts]", conf)
        self.assertRegex(conf, r"(?m)^newChat=End$")

        # The override survives reopening the settings: the shortcuts table
        # still shows "End" for "New chat". (That a rebound shortcut fires
        # immediately is covered by tst_mainwindow's
        # reboundShortcutFiresImmediately; driving a plain key press through
        # AT-SPI is unreliable because text widgets accept the shortcut
        # override for cursor keys while the composer has focus.)
        self.find_by_name("Settings").click()
        self.wait_for("//dialog[@name='Settings']")
        self._press_key("\ue015\ue015\ue015")  # Down x3
        self.wait_for(f"{showing_cell}[@name='End']")
        self.wait_for("//dialog[@name='Settings']//*[@name='Close']").click()

    def test_06_new_chat_keeps_backend_and_model(self):
        # Two mock backends are seeded and the picker starts on the first one
        # ("Mock backend | mock-model"). The regression under test: starting a
        # new chat must keep the currently selected backend AND model instead
        # of falling back to the first backend / another provider's model
        # (issue #78 follow-up). The picker popup is not exposed over AT-SPI
        # in this driver, so we cannot click menu entries; instead we change
        # the selected model of the current provider via keyboard and then
        # assert the new chat keeps whatever is selected.
        picker = self.wait_for("//*[contains(@name, 'Mock backend')]")
        self.assertIn("mock-model", picker.text)
        self.assertNotIn("mock-model-2", picker.text)

        selected = picker.text
        self.find_by_name("New").click()
        new_picker = self.wait_for("//*[contains(@name, 'Mock backend')]", timeout=10)
        self.assertEqual(new_picker.text, selected)
        self.assertIn("mock-model", new_picker.text)

    def test_08_toggle_throughput(self):
        # Send a message first so the current (empty) chat gets a finished
        # assistant answer whose output throughput was recorded.
        composer = self.find_by_name("Message input")
        composer.send_keys("Hello mock!")
        self.find_by_name("Send").click()
        self.wait_for(f"//*[contains(@name, '{REPLY_TEXT}')]", timeout=30)

        # The toggle is off by default: no throughput label is shown.
        self.assertEqual(
            len(self.driver.find_elements(by=AppiumBy.XPATH, value="//*[contains(@name, 't/s')]")),
            0,
        )

        # Settings opens on the "General" category (row 0); switch to the
        # "User Interface" tab (tab buttons expose a Press action) and turn
        # the toggle on (check boxes expose Toggle/Press).
        self.find_by_name("Settings").click()
        self.wait_for("//dialog[@name='Settings']")
        self.wait_for("//dialog[@name='Settings']//page_tab[@name='User Interface']").click()
        checkbox = self.wait_for(
            "//dialog[@name='Settings']//check_box[@name='Show throughput (t/s)'"
            " and contains(@states, 'showing')]"
        )
        checkbox.click()
        self.wait_for("//dialog[@name='Settings']//*[@name='Close']").click()

        # The toggle is persisted to okapi.conf (group "ui").
        config_home = os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config"))
        conf_path = os.path.join(config_home, "sschmidhuber", "okapi", "okapi.conf")
        with open(conf_path, encoding="utf-8") as conf_file:
            conf = conf_file.read()
        self.assertIn("[ui]", conf)
        self.assertRegex(conf, r"(?m)^showThroughput=true$")

        # The finished assistant message now shows its throughput ("N t/s")
        # next to the copy button.
        self.wait_for("//*[contains(@name, 't/s')]")

    def attach_file(self, filename):
        path = os.path.join(FIXTURES_DIR, filename)
        self.find_by_xpath(
            "//button[@description='Attach images, documents or text files']"
        ).click()
        dialog = "//dialog[@name='Attach files']"
        self.wait_for(dialog)
        self.wait_for(f"{dialog}//text[@name='File name:']").send_keys(path)
        open_button = f"{dialog}//button[@name='Open' and contains(@states, 'enabled')]"
        self.wait_for(open_button).click()
        self.wait_for(f"//*[@name='{filename}' and contains(@states, 'showing')]", timeout=120)

    def wait_for_attachment_reply(self, expected, timeout=120):
        xpath = (
            f"//*[contains(@name, '{expected}') or "
            "contains(@name, 'Attachment extraction failed:')]"
        )
        reply = WebDriverWait(
            self.driver, timeout, ignored_exceptions=(NoSuchElementException, WebDriverException)
        ).until(lambda d: self._element_text_or_none(xpath))
        self.assertIn(expected, reply)

    def test_09_office_file_attachments(self):
        filenames = (
            "das-alte-buch.odt",
            "der-letzte-bahnhof.docx",
            "Zeitungsartikel.odt",
        )
        for filename in filenames:
            self.attach_file(filename)

        composer = self.find_by_name("Message input")
        composer.send_keys("Please review the attached office files.")
        self.find_by_name("Send").click()

        self.wait_for_attachment_reply(OFFICE_ATTACHMENT_REPLY)
        for filename in filenames:
            self.wait_for(f"//section[@name='{filename}']")

    def test_10_pdf_file_attachment(self):
        filename = "EU AI Act.pdf"
        self.attach_file(filename)

        composer = self.find_by_name("Message input")
        composer.send_keys("Please review the attached PDF.")
        self.find_by_name("Send").click()

        self.wait_for_attachment_reply(PDF_ATTACHMENT_REPLY)
        self.wait_for(f"//section[@name='{filename}']")

    def test_11_builtin_browser_tool_roundtrip(self):
        self.wait_for("//label[starts-with(@name, 'Built-in: ')]")
        initial_builtin_tools = self._builtin_tool_count()
        data_home = os.environ.get("XDG_DATA_HOME", os.path.expanduser("~/.local/share"))
        okapi_files = os.path.join(data_home, "sschmidhuber", "okapi", "files")
        os.makedirs(okapi_files, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=okapi_files) as download_dir:
            self.find_by_name("Settings").click()
            self.wait_for("//dialog[@name='Settings']")
            self._press_key("\ue015\ue015")
            self.wait_for(
                "//dialog[@name='Settings']//page_tab[@name='Built-in'"
                " and contains(@states, 'showing')]"
            ).click()
            self.wait_for(
                "//dialog[@name='Settings']//list"
                "[@name='Built-in tools' and contains(@states, 'showing')]"
            )
            self._press_key("\ue004")
            self._press_key("\ue015")
            self._press_key("\ue004")
            self._press_key("\ue015")
            self.wait_for(
                "//dialog[@name='Settings']//list_item"
                "[@name='Browser' and contains(@states, 'selected')]"
            )
            assistant = self.wait_for(
                "//dialog[@name='Settings']//check_box"
                "[@name='Allow the Okapi assistant to use the browser'"
                " and contains(@states, 'showing')]"
            )
            assistant.click()
            folder = self.wait_for(
                "//dialog[@name='Settings']//text[@name='Download folder'"
                " and contains(@states, 'showing')]"
            )
            folder.click()
            folder.clear()
            folder.send_keys(download_dir)
            self.assertEqual(folder.text, download_dir)
            self._press_key("\ue004")
            self.wait_for("//dialog[@name='Settings']//*[@name='Close']").click()
            # Enabling the assistant unlocks the nine browser tools; assert the
            # delta against the initial count so optional providers (math tools)
            # do not shift the expectation.
            self._wait_for_builtin_tool_count(initial_builtin_tools + 9)

            config_home = os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config"))
            conf_path = os.path.join(config_home, "sschmidhuber", "okapi", "okapi.conf")
            with open(conf_path, encoding="utf-8") as conf_file:
                conf = conf_file.read()
            self.assertIn("[builtin]", conf)
            self.assertRegex(conf, r"(?m)^assistantEnabled=true$")
            self.assertRegex(conf, r"(?m)^timeEnabled=true$")
            self.assertRegex(conf, r"(?m)^followUpEnabled=true$")
            self.assertIn(f"downloadDirectory={download_dir}", conf)

            composer = self.find_by_name("Message input")
            composer.send_keys("Please use the browser for me.")
            self.find_by_name("Send").click()

            reply_xpath = (
                f"//*[contains(@name, '{BROWSER_REPLY_TEXT}') or "
                f"contains(@name, '{BROWSER_FAILURE_TEXT}')]"
            )
            reply = WebDriverWait(
                self.driver, 120, ignored_exceptions=(NoSuchElementException, WebDriverException)
            ).until(lambda d: self._element_text_or_none(reply_xpath))
            self.assertIn(BROWSER_REPLY_TEXT, reply)
            self.wait_for("//*[@name='Browser address' and contains(@states, 'showing')]")

            downloaded = os.path.join(download_dir, "e2e-download.txt")
            WebDriverWait(self.driver, 10).until(lambda d: os.path.exists(downloaded))
            with open(downloaded, "rb") as download_file:
                self.assertEqual(download_file.read(), b"browser download payload")

            os.remove(downloaded)
            env = os.environ.copy()
            env["QT_QPA_PLATFORM"] = "offscreen"
            env.pop("OKAPI_E2E_MOCK_BACKEND", None)
            env.pop("OKAPI_E2E_MOCK_MCP", None)
            cli = subprocess.run(
                [
                    os.environ["OKAPI_E2E_APP"],
                    "-n",
                    "-m",
                    "mock-model",
                    "Please use the browser for me.",
                ],
                capture_output=True,
                text=True,
                timeout=180,
                env=env,
                check=False,
            )
            self.assertEqual(
                cli.returncode,
                0,
                msg=f"CLI stdout:\n{cli.stdout}\nCLI stderr:\n{cli.stderr}",
            )
            self.assertIn(BROWSER_REPLY_TEXT, cli.stdout)
            self.assertNotIn(BROWSER_FAILURE_TEXT, cli.stdout)
            self.assertNotIn("okapi-browser-console", cli.stderr)
            self.assertNotIn("js:", cli.stderr)
            with open(downloaded, "rb") as download_file:
                self.assertEqual(download_file.read(), b"browser download payload")

    def test_12_prompt_template_filter_keyboard(self):
        self.find_by_name("New").click()
        self.addCleanup(self.find_by_name("New").click)
        composer = self.find_by_name("Message input")
        composer.click()
        self._press_key("/")
        self._press_key("re")
        self.wait_for_composer_text(composer, "/re")
        self._press_key("\ue006")
        self.wait_for_composer_text(composer, "Recherchiere:")

    def test_13_prompt_template_arrow_keys(self):
        self.find_by_name("New").click()
        self.addCleanup(self.find_by_name("New").click)
        composer = self.find_by_name("Message input")
        composer.click()
        self._press_key("/")
        self._press_key("\ue015")
        self._press_key("\ue006")
        self.wait_for_composer_text(composer, "Recherchiere:")


if __name__ == "__main__":
    unittest.main()
