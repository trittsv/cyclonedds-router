#!/usr/bin/env python3
#
# Copyright(c) 2026 Contributors to the Eclipse Foundation
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License v. 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
# v. 1.0 which is available at
# http://www.eclipse.org/org/documents/edl-v10.php.
#
# SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause
#
"""Reports the failed tests in the JUnit file of ctest as annotations of GitHub Actions, these are shown on
the page of the run."""
import os
import re
import sys
import xml.etree.ElementTree as ET

LIMIT = 3500

failed = [t for t in ET.parse(sys.argv[1]).getroot().iter("testcase") if t.get("status") == "fail"]
names = ", ".join(t.get("name") for t in failed)
if failed:
    print(f"::error title={len(failed)} failed tests::{names}")
# there is a limit of 10 for each step
for test in failed[:9]:
    text = re.sub(r"[^\x20-\x7e\n]", "", test.findtext("system-out") or "no output")
    # the interesting part of what the sanitizers report
    text = re.sub(r" \(BuildId: \w+\)| \([^ ()]*\+0x[0-9a-f]+\)", "", text).replace(os.getcwd() + "/", "")
    text = re.sub(r"\n +#([5-9]|\d\d) .*", "", text)
    if len(text) > LIMIT:
        text = text[:LIMIT // 2] + "\n[...]\n" + text[-LIMIT // 2:]
    text = text.replace("%", "%25").replace("\n", "%0A")
    print(f"::error title={test.get('name')}::{text}")
