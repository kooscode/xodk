// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The perf_profiler samples' shared on-screen meter: the frame time against the frame budget in force
// (xodk::profile::GetFrameBudget) as a bar, a large OVER BUDGET or ON BUDGET line, a moving indicator and the longest
// frame in the report period. Samples with a cost that does not show as frame time (a worker thread, memory) pass
// their own bar and symptom.

#pragma once

#include <cmath>
#include <cstdio>
#include <xodk.hpp>

namespace perf_meter {

inline void DrawFrameMeter(const xodk::graphics::gl::FrameReport &report, float budgetMs, const char *title,
                           const char *symptom = nullptr, float extraFraction = -1.0f, const char *extraText = nullptr,
                           bool extraWarning = false)
{
    constexpr float WIDTH = 420.0f;
    const bool frameOver = report.averageFrameMilliseconds > budgetMs || report.longestFrameMilliseconds > budgetMs * 1.25f;
    const bool over = frameOver || extraWarning;
    const float height = 142.0f + (extraFraction >= 0.0f ? 30.0f : 0.0f) + (symptom != nullptr ? 18.0f : 0.0f);
    xodk::ui::Panel panel = xodk::ui::DrawPanel(xodk::ui::Rect{16.0f, 16.0f, WIDTH, height}, 10.0f);
    xodk::ui::DrawPanelHeading(panel, title);
    const xodk::ui::Theme &theme = xodk::ui::GetTheme();
    const char *status = over ? "OVER BUDGET" : "ON BUDGET";
    xodk::ui::DrawFittedText(panel.x, panel.y, xodk::ui::FitText(status, panel.width, 2.0f, 2.0f, 1),
                             over ? theme.error : theme.accentLight);
    panel.y += xodk::ui::GetTextHeight(2.0f) + 2.0f;
    char text[160];
    std::snprintf(text, sizeof(text), "frame %.1f ms / budget %.1f ms   %.0f fps",
                  static_cast<double>(report.averageFrameMilliseconds), static_cast<double>(budgetMs),
                  static_cast<double>(report.framesPerSecond));
    xodk::ui::DrawFittedText(panel.x, panel.y, xodk::ui::FitText(text, panel.width, 1.0f, 1.0f, 1), theme.text);
    panel.y += xodk::ui::GetTextHeight(1.0f) + 2.0f;
    xodk::ui::DrawProgressBar(xodk::ui::Rect{panel.x, panel.y, panel.width, 14.0f},
                              std::fmin(report.averageFrameMilliseconds / budgetMs, 1.0f), over);
    panel.y += 18.0f;
    // A small bar sweeping steadily left to right: a missed frame is visible as a step in the sweep.
    const float phase = std::fmod(static_cast<float>(SDL_GetTicks()) * 0.001f * 0.8f, 1.0f);
    xodk::ui::DrawProgressBar(xodk::ui::Rect{panel.x, panel.y, panel.width, 6.0f}, phase, false);
    panel.y += 10.0f;
    std::snprintf(text, sizeof(text), "longest %.1f ms   CPU %.1f ms   GPU %.1f ms",
                  static_cast<double>(report.longestFrameMilliseconds), static_cast<double>(report.averageCpuMilliseconds),
                  static_cast<double>(report.averageGpuMilliseconds));
    xodk::ui::DrawFittedText(panel.x, panel.y, xodk::ui::FitText(text, panel.width, 1.0f, 1.0f, 1), theme.dimText);
    panel.y += xodk::ui::GetTextHeight(1.0f) + 2.0f;
    if (extraFraction >= 0.0f) {
        xodk::ui::DrawFittedText(panel.x, panel.y, xodk::ui::FitText(extraText != nullptr ? extraText : "extra",
                                                                     panel.width, 1.0f, 1.0f, 1),
                                 extraWarning ? theme.warning : theme.text);
        panel.y += xodk::ui::GetTextHeight(1.0f) + 2.0f;
        xodk::ui::DrawProgressBar(xodk::ui::Rect{panel.x, panel.y, panel.width, 10.0f},
                                  std::fmin(std::fmax(extraFraction, 0.0f), 1.0f), extraWarning);
        panel.y += 14.0f;
    }
    if (symptom != nullptr) {
        xodk::ui::DrawFittedText(panel.x, panel.y, xodk::ui::FitText(symptom, panel.width, 1.0f, 1.0f, 1),
                                 over ? theme.error : theme.warning);
    }
}

}  // namespace perf_meter
