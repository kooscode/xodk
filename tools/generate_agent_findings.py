#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Writes the two findings pages from the profiler's one rules table (PROFILE_FINDING_RULES in tools/xodk/xodk.py):
sdk/agents/findings.md, the full reading of each finding for coding agents, and sdk/docs/profiler/findings.md, one
table a person looks a finding up in. Run after changing rules: python3 tools/generate_agent_findings.py; --check
exits 1 when either file is stale."""
import importlib.util
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("xodk", ROOT / "tools" / "xodk" / "xodk.py")
xodk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(xodk)


def metric(rule_id, rule):
    category = rule["category"]
    if rule_id == "hitches":
        return "frames.longestMilliseconds and frames.overBudget"
    if category == "frame":
        return "frames.averageMilliseconds and frames.overBudget"
    if category == "bottleneck":
        return "verdict.bottleneck, waits.swap and gpu.averageMilliseconds"
    if rule_id == "span_dominates":
        return "the top span's selfMilliseconds a frame"
    if category == "cpu":
        return "cpu.self[0].share, cpu.titleLines or cpu.threads"
    if category == "counters":
        return "cpu.counters.rates and the per-function counts"
    if category == "threads":
        return "blocks and switches (waits, preemptions, ready time)"
    if category == "draws":
        return "draws.perFrame, averageMicroseconds, groupsSent or stagedKilobytesPerFrame"
    if category == "gpu":
        return "capturedFrame.overdraw, costliest or full-screen draws"
    if category == "nv2a":
        return "nv2a.findings[].gpuMilliseconds, capturedFrame or profile whatif GPU ms"
    if category == "memory":
        return "memory counters, allocations.outstandingBytes, churn or resources"
    if category == "io":
        return "files.slowest, files.bySite or files.byPath"
    if category == "audio":
        return "audio dryMarks, buffered ms or the audio mix span"
    return "overwritten, captureQuality.trust or gaps"


lines = [
    "# Profiler findings for coding agents",
    "",
    "Generated from the profiler's rules table (`PROFILE_FINDING_RULES` in `bin/xodk`); do not edit by",
    "hand. Each entry gives what it means, how to confirm it, fixes in order of effort, the metric that must move,",
    "the guide section and the sample. Capture quality findings print before performance findings; a finding never",
    "fires on xemu timings. Work through the loop in `optimize.md`.",
    "",
]
order = list(xodk.PROFILE_FINDING_RULES)
for category, title in (("capture", "Capture quality"), ("frame", "Frame"), ("bottleneck", "Bottleneck"),
                        ("cpu", "CPU"), ("threads", "Threads"), ("draws", "Draw submission"), ("gpu", "GPU"),
                        ("nv2a", "NV2A pipeline"), ("memory", "Memory"), ("io", "File I/O"), ("audio", "Audio"),
                        ("counters", "Hardware counters")):
    ids = [rule_id for rule_id in order if xodk.PROFILE_FINDING_RULES[rule_id]["category"] == category]
    if not ids:
        continue
    lines += [f"## {title}", ""]
    for rule_id in ids:
        rule = xodk.PROFILE_FINDING_RULES[rule_id]
        learn = "../" + rule["learn"]
        sample = ("../" + rule["sample"] + "/README.md") if rule.get("sample") else ""
        thresholds = ", ".join(f"`{key}` {value}" for key, value in rule["thresholds"].items())
        lines.append(f"### {rule_id}")
        lines.append("")
        lines.append(f"- **Means:** {rule.get('means', rule_id)}")
        lines.append(f"- **Severity, confidence:** {rule['severity']}, {rule['confidence']}.")
        confirm = "Read `where` and `evidence` (metric, value, threshold) in the report; check `verdict.trust` first."
        if rule.get("captureMore"):
            confirm += f" If the data is missing, capture with `{rule['captureMore']}`."
        lines.append(f"- **Confirm:** {confirm}")
        lines.append(f"- **Fixes, cheapest first:** " + " ".join(rule["fix"]))
        lines.append(f"- **Metric that must move:** {metric(rule_id, rule)}.")
        if thresholds:
            lines.append(f"- **Thresholds:** {thresholds}.")
        links = [f"[guide]({learn})"]
        if sample:
            links.append(f"[sample]({sample})")
        lines.append(f"- **Learn and try:** " + ", ".join(links) + ".")
        lines.append("")
text = "\n".join(lines).rstrip() + "\n"


# The page for people: one table per category. The link text of a guide section is its heading in docs/profiler.md.
def anchor(heading):
    return re.sub(r"[^a-z0-9 -]", "", heading.lower()).replace(" ", "-")


guide = (ROOT / "sdk" / "docs" / "profiler.md").read_text()
sections = {anchor(heading): heading for heading in re.findall(r"^#{2,3} (.+)$", guide, re.M)}
table = [
    "# Findings",
    "",
    "A finding is one thing the profiler noticed in a capture. The report and the profile view list findings by the",
    "milliseconds a frame they cost, each with the call site it was measured at. Look the finding's id up here for what",
    "it means and what to change. The last two columns link to the part of [the guide](../profiler.md) that shows how",
    "to read it and to a sample that has it.",
    "",
    "Capture quality findings come first in a report: fix those before trusting the rest. No finding is drawn from",
    "xemu timings. This page is generated from the rules table in the tool; `bin/xodk profile report FILE --json`",
    "carries the same text.",
    "",
]
for category, title in (("capture", "Capture quality"), ("frame", "Frame"), ("bottleneck", "Bottleneck"),
                        ("cpu", "CPU"), ("counters", "Hardware counters"), ("threads", "Threads"),
                        ("draws", "Draw calls"), ("gpu", "GPU frame"), ("nv2a", "NV2A pipeline"), ("memory", "Memory"),
                        ("io", "File I/O"), ("audio", "Audio")):
    ids = [rule_id for rule_id in order if xodk.PROFILE_FINDING_RULES[rule_id]["category"] == category]
    if not ids:
        continue
    table += [f"## {title}", "", "| Finding | What it means | What to change | Read | Sample |", "|---|---|---|---|---|"]
    for rule_id in ids:
        rule = xodk.PROFILE_FINDING_RULES[rule_id]
        page, _, section = rule["learn"].partition("#")
        if section:
            if section not in sections:
                sys.exit(f"{rule_id}: docs/profiler.md has no section #{section}")
            read = f"[{sections[section]}](../profiler.md#{section})"
        else:
            read = f"[{pathlib.PurePosixPath(page).stem.replace('_', ' ').capitalize()}]({page.removeprefix('docs/profiler/')})"
        sample = ""
        if rule.get("sample"):
            name = pathlib.PurePosixPath(rule["sample"]).name
            sample = f"[{name}](../../{rule['sample']}/README.md)"
        table.append(f"| `{rule_id}` | {rule.get('means', rule_id)} | {' '.join(rule['fix'])} | {read} | {sample} |")
    table.append("")
table_text = "\n".join(table).rstrip() + "\n"

outputs = ((ROOT / "sdk" / "agents" / "findings.md", text), (ROOT / "sdk" / "docs" / "profiler" / "findings.md", table_text))
if "--check" in sys.argv:
    for out, wanted in outputs:
        if not out.exists() or out.read_text() != wanted:
            print(f"{out} is stale: run python3 tools/generate_agent_findings.py", file=sys.stderr)
            sys.exit(1)
        print(f"{out}: up to date")
else:
    for out, wanted in outputs:
        out.write_text(wanted)
        print(f"wrote {out} ({len(xodk.PROFILE_FINDING_RULES)} rules)")
