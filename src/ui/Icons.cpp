#include "ui/Icons.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace camscreen {

namespace {

ImU32 ToU32(const ImVec4& c, float alphaMul = 1.0f) {
    ImVec4 v = c;
    v.w = std::clamp(v.w * alphaMul, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(v);
}

float DbToNorm(float db) {
    // Map [-60 dB .. 0 dB] -> [0.0 .. 1.0]
    return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
}

} // namespace

void UiWidgets::DrawIcon(ImDrawList* dl, VectorIcon icon, ImVec2 c, float s, ImU32 col, float t) {
    const float r = s * 0.5f;
    switch (icon) {
        case VectorIcon::Monitor: {
            dl->AddRect(ImVec2(c.x - r, c.y - r * 0.78f), ImVec2(c.x + r, c.y + r * 0.45f), col, s * 0.14f, 0, t);
            dl->AddLine(ImVec2(c.x, c.y + r * 0.45f), ImVec2(c.x, c.y + r * 0.85f), col, t);
            dl->AddLine(ImVec2(c.x - r * 0.45f, c.y + r * 0.85f), ImVec2(c.x + r * 0.45f, c.y + r * 0.85f), col, t);
            break;
        }
        case VectorIcon::Window: {
            dl->AddRect(ImVec2(c.x - r, c.y - r * 0.8f), ImVec2(c.x + r, c.y + r * 0.8f), col, s * 0.14f, 0, t);
            dl->AddLine(ImVec2(c.x - r, c.y - r * 0.35f), ImVec2(c.x + r, c.y - r * 0.35f), col, t);
            dl->AddCircleFilled(ImVec2(c.x - r * 0.65f, c.y - r * 0.58f), s * 0.065f, col);
            dl->AddCircleFilled(ImVec2(c.x - r * 0.35f, c.y - r * 0.58f), s * 0.065f, col);
            break;
        }
        case VectorIcon::Region: {
            const float arm = r * 0.52f;
            // Four crisp viewfinder corners
            dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x - r + arm, c.y - r), col, t);
            dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x - r, c.y - r + arm), col, t);
            dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r - arm, c.y - r), col, t);
            dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x + r, c.y - r + arm), col, t);
            dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x - r + arm, c.y + r), col, t);
            dl->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x - r, c.y + r - arm), col, t);
            dl->AddLine(ImVec2(c.x + r, c.y + r), ImVec2(c.x + r - arm, c.y + r), col, t);
            dl->AddLine(ImVec2(c.x + r, c.y + r), ImVec2(c.x + r, c.y + r - arm), col, t);
            dl->AddCircleFilled(c, s * 0.09f, col);
            break;
        }
        case VectorIcon::Mic:
        case VectorIcon::MicMuted: {
            const float mw = r * 0.42f;
            dl->AddRect(ImVec2(c.x - mw, c.y - r * 0.92f), ImVec2(c.x + mw, c.y + r * 0.16f), col, mw, 0, t);
            dl->PathArcTo(ImVec2(c.x, c.y - r * 0.05f), r * 0.72f, 0.15f, 3.14159f - 0.15f, 16);
            dl->PathStroke(col, 0, t);
            dl->AddLine(ImVec2(c.x, c.y + r * 0.67f), ImVec2(c.x, c.y + r * 0.96f), col, t);
            dl->AddLine(ImVec2(c.x - r * 0.42f, c.y + r * 0.96f), ImVec2(c.x + r * 0.42f, c.y + r * 0.96f), col, t);
            if (icon == VectorIcon::MicMuted) {
                dl->AddLine(ImVec2(c.x - r * 0.85f, c.y - r * 0.85f),
                            ImVec2(c.x + r * 0.85f, c.y + r * 0.85f),
                            ToU32(EmeraldPalette::Danger), t * 1.15f);
            }
            break;
        }
        case VectorIcon::Headphones: {
            dl->PathArcTo(ImVec2(c.x, c.y + r * 0.08f), r * 0.82f, 3.14159f, 6.28318f, 18);
            dl->PathStroke(col, 0, t);
            dl->AddRectFilled(ImVec2(c.x - r * 0.95f, c.y + r * 0.02f), ImVec2(c.x - r * 0.52f, c.y + r * 0.78f), col, s * 0.14f);
            dl->AddRectFilled(ImVec2(c.x + r * 0.52f, c.y + r * 0.02f), ImVec2(c.x + r * 0.95f, c.y + r * 0.78f), col, s * 0.14f);
            break;
        }
        case VectorIcon::Settings: {
            dl->AddCircle(c, r * 0.36f, col, 16, t);
            dl->AddCircle(c, r * 0.72f, col, 16, t * 0.85f);
            for (int i = 0; i < 6; ++i) {
                float a = static_cast<float>(i) * (3.1415926f / 3.0f);
                ImVec2 p0(c.x + std::cos(a) * r * 0.70f, c.y + std::sin(a) * r * 0.70f);
                ImVec2 p1(c.x + std::cos(a) * r * 0.98f, c.y + std::sin(a) * r * 0.98f);
                dl->AddLine(p0, p1, col, t * 1.25f);
            }
            break;
        }
        case VectorIcon::Speaker:
        case VectorIcon::SpeakerMuted: {
            ImVec2 pts[4] = {
                ImVec2(c.x - r * 0.85f, c.y - r * 0.32f),
                ImVec2(c.x - r * 0.38f, c.y - r * 0.32f),
                ImVec2(c.x + r * 0.12f, c.y - r * 0.76f),
                ImVec2(c.x + r * 0.12f, c.y + r * 0.76f)
            };
            dl->AddQuadFilled(pts[0], pts[1], ImVec2(c.x - r * 0.38f, c.y + r * 0.32f), ImVec2(c.x - r * 0.85f, c.y + r * 0.32f), col);
            dl->AddTriangleFilled(pts[1], pts[2], pts[3], col);
            dl->AddTriangleFilled(pts[1], pts[3], ImVec2(c.x - r * 0.38f, c.y + r * 0.32f), col);
            if (icon == VectorIcon::Speaker) {
                dl->PathArcTo(ImVec2(c.x + r * 0.16f, c.y), r * 0.45f, -0.8f, 0.8f, 10);
                dl->PathStroke(col, 0, t);
                dl->PathArcTo(ImVec2(c.x + r * 0.16f, c.y), r * 0.78f, -0.85f, 0.85f, 12);
                dl->PathStroke(col, 0, t);
            } else {
                dl->AddLine(ImVec2(c.x + r * 0.32f, c.y - r * 0.38f), ImVec2(c.x + r * 0.90f, c.y + r * 0.38f),
                            ToU32(EmeraldPalette::Danger), t);
                dl->AddLine(ImVec2(c.x + r * 0.90f, c.y - r * 0.38f), ImVec2(c.x + r * 0.32f, c.y + r * 0.38f),
                            ToU32(EmeraldPalette::Danger), t);
            }
            break;
        }
        case VectorIcon::RecordDot: {
            dl->AddCircle(c, r * 0.88f, col, 20, t);
            dl->AddCircleFilled(c, r * 0.46f, col, 20);
            break;
        }
        case VectorIcon::StopSquare: {
            dl->AddRectFilled(ImVec2(c.x - r * 0.56f, c.y - r * 0.56f),
                              ImVec2(c.x + r * 0.56f, c.y + r * 0.56f), col, s * 0.12f);
            break;
        }
        case VectorIcon::PauseBars: {
            dl->AddRectFilled(ImVec2(c.x - r * 0.55f, c.y - r * 0.65f), ImVec2(c.x - r * 0.16f, c.y + r * 0.65f), col, s * 0.08f);
            dl->AddRectFilled(ImVec2(c.x + r * 0.16f, c.y - r * 0.65f), ImVec2(c.x + r * 0.55f, c.y + r * 0.65f), col, s * 0.08f);
            break;
        }
        case VectorIcon::PlayTriangle: {
            dl->AddTriangleFilled(
                ImVec2(c.x - r * 0.45f, c.y - r * 0.68f),
                ImVec2(c.x - r * 0.45f, c.y + r * 0.68f),
                ImVec2(c.x + r * 0.68f, c.y), col);
            break;
        }
        case VectorIcon::Folder: {
            ImVec2 p[6] = {
                ImVec2(c.x - r, c.y - r * 0.62f),
                ImVec2(c.x - r * 0.20f, c.y - r * 0.62f),
                ImVec2(c.x, c.y - r * 0.36f),
                ImVec2(c.x + r, c.y - r * 0.36f),
                ImVec2(c.x + r, c.y + r * 0.68f),
                ImVec2(c.x - r, c.y + r * 0.68f)
            };
            dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, t);
            break;
        }
        case VectorIcon::Refresh: {
            dl->PathArcTo(c, r * 0.74f, -2.5f, 2.2f, 18);
            dl->PathStroke(col, 0, t);
            ImVec2 tip(c.x + std::cos(-2.5f) * r * 0.74f, c.y + std::sin(-2.5f) * r * 0.74f);
            dl->AddTriangleFilled(tip, ImVec2(tip.x + r * 0.42f, tip.y - r * 0.15f),
                                  ImVec2(tip.x + r * 0.12f, tip.y + r * 0.40f), col);
            break;
        }
        case VectorIcon::Cursor: {
            ImVec2 p[4] = {
                ImVec2(c.x - r * 0.55f, c.y - r * 0.85f),
                ImVec2(c.x + r * 0.70f, c.y + r * 0.15f),
                ImVec2(c.x + r * 0.05f, c.y + r * 0.25f),
                ImVec2(c.x - r * 0.35f, c.y + r * 0.85f)
            };
            dl->AddPolyline(p, 4, col, ImDrawFlags_Closed, t);
            break;
        }
        case VectorIcon::Multitrack: {
            for (int row = -1; row <= 1; ++row) {
                float y = c.y + row * r * 0.56f;
                dl->AddLine(ImVec2(c.x - r * 0.9f, y), ImVec2(c.x + r * 0.9f, y), col, t);
                float knobX = c.x + (row == 0 ? r * 0.32f : -r * 0.26f);
                dl->AddCircleFilled(ImVec2(knobX, y), r * 0.22f, col);
            }
            break;
        }
        case VectorIcon::Minimize: {
            dl->AddLine(ImVec2(c.x - r * 0.68f, c.y + r * 0.15f), ImVec2(c.x + r * 0.68f, c.y + r * 0.15f), col, t);
            break;
        }
        case VectorIcon::TrayDown: {
            dl->AddLine(ImVec2(c.x, c.y - r * 0.72f), ImVec2(c.x, c.y + r * 0.35f), col, t);
            dl->AddLine(ImVec2(c.x - r * 0.44f, c.y - r * 0.08f), ImVec2(c.x, c.y + r * 0.38f), col, t);
            dl->AddLine(ImVec2(c.x + r * 0.44f, c.y - r * 0.08f), ImVec2(c.x, c.y + r * 0.38f), col, t);
            dl->AddLine(ImVec2(c.x - r * 0.68f, c.y + r * 0.72f), ImVec2(c.x + r * 0.68f, c.y + r * 0.72f), col, t);
            break;
        }
        case VectorIcon::Maximize: {
            dl->AddRect(ImVec2(c.x - r * 0.64f, c.y - r * 0.64f), ImVec2(c.x + r * 0.64f, c.y + r * 0.64f), col, s * 0.08f, 0, t);
            break;
        }
        case VectorIcon::Close: {
            dl->AddLine(ImVec2(c.x - r * 0.62f, c.y - r * 0.62f), ImVec2(c.x + r * 0.62f, c.y + r * 0.62f), col, t);
            dl->AddLine(ImVec2(c.x + r * 0.62f, c.y - r * 0.62f), ImVec2(c.x - r * 0.62f, c.y + r * 0.62f), col, t);
            break;
        }
    }
}

bool UiWidgets::CapsuleToggle(const char* id, bool* value, float dpiScale) {
    static std::unordered_map<ImGuiID, float> s_anim;
    const float w = std::round(44.0f * dpiScale);
    const float h = std::round(24.0f * dpiScale);
    const float radius = h * 0.5f;

    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (clicked && value) {
        *value = !(*value);
    }

    ImGuiID gid = ImGui::GetItemID();
    float target = (value && *value) ? 1.0f : 0.0f;
    float& t = s_anim[gid];
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    t += (target - t) * (1.0f - std::exp(-16.0f * dt));
    if (std::fabs(target - t) < 0.002f) t = target;

    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const auto& P = Theme::Current();
    ImVec4 bgOff = P.BgInput;
    ImVec4 bgOn  = hovered ? P.ButtonHover : P.ButtonAccent;
    ImVec4 bg(
        bgOff.x + (bgOn.x - bgOff.x) * t,
        bgOff.y + (bgOn.y - bgOff.y) * t,
        bgOff.z + (bgOn.z - bgOff.z) * t,
        1.0f);

    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ToU32(bg), radius);
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h),
                ToU32(t > 0.5f ? P.ButtonHover : P.BorderBright), radius, 0, 1.0f);

    const float pad = 3.0f * dpiScale;
    const float knobR = radius - pad;
    const float knobX = pos.x + radius + t * (w - h);
    const float knobY = pos.y + radius;
    dl->AddCircleFilled(ImVec2(knobX, knobY), knobR, ToU32(P.TextPrimary), 20);
    return clicked;
}

bool UiWidgets::CapsuleButton(const char* id, const char* label, VectorIcon icon,
                              ImVec2 size, ImVec4 fillCol, ImVec4 hoverCol, ImVec4 textCol,
                              float dpiScale, float glowPulse) {
    static std::unordered_map<ImGuiID, float> s_hoverAnim;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool held    = ImGui::IsItemActive();

    ImGuiID gid = ImGui::GetItemID();
    float& hAnim = s_hoverAnim[gid];
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    float target = hovered ? 1.0f : 0.0f;
    hAnim += (target - hAnim) * (1.0f - std::exp(-14.0f * dt));
    if (std::fabs(target - hAnim) < 0.002f) hAnim = target;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float radius = size.y * 0.5f;

    // Soft outer glow when hovered or pulsing during active recording
    float glowStrength = std::max(hAnim * 0.22f, glowPulse * 0.32f);
    if (glowStrength > 0.01f) {
        float expand = (4.0f + glowPulse * 4.0f) * dpiScale;
        dl->AddRectFilled(
            ImVec2(pos.x - expand, pos.y - expand),
            ImVec2(pos.x + size.x + expand, pos.y + size.y + expand),
            ToU32(hoverCol, glowStrength * 0.55f), radius + expand);
    }

    ImVec4 col(
        fillCol.x + (hoverCol.x - fillCol.x) * hAnim,
        fillCol.y + (hoverCol.y - fillCol.y) * hAnim,
        fillCol.z + (hoverCol.z - fillCol.z) * hAnim,
        fillCol.w);
    if (held) {
        col.x *= 0.88f; col.y *= 0.88f; col.z *= 0.88f;
    }

    const auto& P = Theme::Current();
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ToU32(col), radius);
    dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y),
                ToU32(P.TextPrimary, 0.14f + 0.15f * hAnim), radius, 0, 1.0f);

    const float iconSize = 15.0f * dpiScale;
    const float gap = 8.0f * dpiScale;
    ImVec2 textSz = ImGui::CalcTextSize(label);
    const float totalW = iconSize + gap + textSz.x;
    const float startX = pos.x + (size.x - totalW) * 0.5f;
    const float centerY = pos.y + size.y * 0.5f;

    DrawIcon(dl, icon, ImVec2(startX + iconSize * 0.5f, centerY), iconSize, ToU32(textCol), 1.9f * dpiScale);
    dl->AddText(ImVec2(startX + iconSize + gap, centerY - textSz.y * 0.5f), ToU32(textCol), label);
    return clicked;
}

bool UiWidgets::IconButton(const char* id, VectorIcon icon, float boxSize,
                           ImVec4 iconCol, ImVec4 hoverBg, float dpiScale, const char* tooltip) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(boxSize, boxSize));
    bool hovered = ImGui::IsItemHovered();

    const auto& P = Theme::Current();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered) {
        dl->AddRectFilled(pos, ImVec2(pos.x + boxSize, pos.y + boxSize), ToU32(hoverBg), boxSize * 0.5f);
    }
    ImVec2 center(pos.x + boxSize * 0.5f, pos.y + boxSize * 0.5f);
    DrawIcon(dl, icon, center, boxSize * 0.44f, ToU32(hovered ? P.TextPrimary : iconCol), 1.6f * dpiScale);

    if (hovered && tooltip && tooltip[0] != '\0') {
        ImGui::SetTooltip("%s", tooltip);
    }
    return clicked;
}

bool UiWidgets::NavModeButton(const char* id, const char* label, VectorIcon icon,
                              bool active, float width, float height, float dpiScale) {
    static std::unordered_map<ImGuiID, float> s_anim;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height));
    bool hovered = ImGui::IsItemHovered();

    ImGuiID gid = ImGui::GetItemID();
    float& a = s_anim[gid];
    float target = active ? 1.0f : (hovered ? 0.45f : 0.0f);
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    a += (target - a) * (1.0f - std::exp(-15.0f * dt));
    if (std::fabs(target - a) < 0.002f) a = target;

    const auto& P = Theme::Current();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float radius = height * 0.5f;

    if (a > 0.01f) {
        ImVec4 bg = active ? ImVec4(P.ButtonAccent.x, P.ButtonAccent.y, P.ButtonAccent.z, 0.18f * a)
                           : ImVec4(P.Border.x, P.Border.y, P.Border.z, 0.45f * a);
        dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), ToU32(bg), radius);
        if (active) {
            dl->AddRect(pos, ImVec2(pos.x + width, pos.y + height),
                        ToU32(P.ButtonAccent, 0.52f * a), radius, 0, 1.0f);
            float barH = height * 0.48f * a;
            float cy = pos.y + height * 0.5f;
            dl->AddRectFilled(
                ImVec2(pos.x + 2.0f * dpiScale, cy - barH * 0.5f),
                ImVec2(pos.x + 5.5f * dpiScale, cy + barH * 0.5f),
                ToU32(P.AccentNeon), 3.0f * dpiScale);
        }
    }

    const float iconSize = 16.0f * dpiScale;
    const float centerY = pos.y + height * 0.5f;
    ImVec4 fg = active ? P.ButtonHover
                       : (hovered ? P.TextPrimary : P.TextSecondary);
    DrawIcon(dl, icon, ImVec2(pos.x + 22.0f * dpiScale, centerY), iconSize, ToU32(fg), 1.75f * dpiScale);

    ImVec2 txtSz = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(pos.x + 40.0f * dpiScale, centerY - txtSz.y * 0.5f),
                ToU32(active ? P.TextPrimary : fg), label);
    return clicked;
}

bool UiWidgets::SegmentedPills(const char* id, int* currentIdx, const char* const* labels,
                               int count, float height, float dpiScale) {
    if (!currentIdx || !labels || count <= 0) return false;
    bool changed = false;

    ImGui::PushID(id);
    const float pad = 3.0f * dpiScale;
    const float availW = ImGui::GetContentRegionAvail().x;
    const float segW = std::max(60.0f * dpiScale, (availW - pad * 2.0f) / static_cast<float>(count));
    const float totalW = segW * static_cast<float>(count) + pad * 2.0f;

    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float radius = height * 0.5f;

    const auto& P = Theme::Current();
    dl->AddRectFilled(origin, ImVec2(origin.x + totalW, origin.y + height),
                      ToU32(P.BgInput), radius);
    dl->AddRect(origin, ImVec2(origin.x + totalW, origin.y + height),
                ToU32(P.Border), radius, 0, 1.0f);

    for (int i = 0; i < count; ++i) {
        ImVec2 p0(origin.x + pad + static_cast<float>(i) * segW, origin.y + pad);
        ImVec2 p1(p0.x + segW, origin.y + height - pad);
        ImGui::SetCursorScreenPos(p0);
        ImGui::PushID(i);
        bool clicked = ImGui::InvisibleButton("##seg", ImVec2(segW, height - pad * 2.0f));
        bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();

        if (clicked && *currentIdx != i) {
            *currentIdx = i;
            changed = true;
        }

        const bool sel = (*currentIdx == i);
        if (sel) {
            dl->AddRectFilled(p0, p1, ToU32(P.ButtonAccent), (height - pad * 2.0f) * 0.5f);
        } else if (hovered) {
            dl->AddRectFilled(p0, p1, ToU32(P.BgElevated), (height - pad * 2.0f) * 0.5f);
        }

        ImVec2 ts = ImGui::CalcTextSize(labels[i]);
        ImVec4 tc = sel ? P.TextDark
                        : (hovered ? P.TextPrimary : P.TextSecondary);
        dl->AddText(ImVec2(p0.x + (segW - ts.x) * 0.5f, p0.y + ((p1.y - p0.y) - ts.y) * 0.5f),
                    ToU32(tc), labels[i]);
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height));
    ImGui::Dummy(ImVec2(totalW, 0.0f));
    ImGui::PopID();
    return changed;
}

void UiWidgets::DrawVuMeter(const char* id, float rmsDb, float peakHoldDb,
                            bool muted, bool showGateLine, float gateThreshDb,
                            float width, float height, float dpiScale) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    (void)id;

    const auto& P = Theme::Current();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float radius = height * 0.5f;

    dl->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), ToU32(P.BgInput), radius);

    const float normRms  = muted ? 0.0f : DbToNorm(rmsDb);
    const float normPeak = muted ? 0.0f : DbToNorm(peakHoldDb);

    if (normRms > 0.005f) {
        const float fillW = std::max(height, width * normRms);
        const float splitGreen = width * 0.75f;
        const float splitAmber = width * 0.90f;

        float gEnd = std::min(fillW, splitGreen);
        if (P.isAnimated && P.animVis && gEnd > 4.0f) {
            Theme::DrawGradientBar(dl, pos, ImVec2(pos.x + gEnd, pos.y + height),
                                   P.VisualizerLeft, P.VisualizerRight);
        } else {
            dl->AddRectFilled(pos, ImVec2(pos.x + gEnd, pos.y + height),
                              ToU32(P.VisualizerLeft), radius);
        }
        if (fillW > splitGreen) {
            float aEnd = std::min(fillW, splitAmber);
            dl->AddRectFilled(ImVec2(pos.x + splitGreen, pos.y), ImVec2(pos.x + aEnd, pos.y + height),
                              ToU32(P.Amber), 0.0f);
        }
        if (fillW > splitAmber) {
            dl->AddRectFilled(ImVec2(pos.x + splitAmber, pos.y), ImVec2(pos.x + fillW, pos.y + height),
                              ToU32(P.Danger), radius, ImDrawFlags_RoundCornersRight);
        }
    }

    if (normPeak > 0.02f) {
        float px = pos.x + width * normPeak;
        dl->AddLine(ImVec2(px, pos.y + 1.0f), ImVec2(px, pos.y + height - 1.0f),
                    ToU32(P.VisualizerRight), 2.0f * dpiScale);
    }

    if (showGateLine) {
        float gx = pos.x + width * DbToNorm(gateThreshDb);
        dl->AddLine(ImVec2(gx, pos.y - 2.0f * dpiScale), ImVec2(gx, pos.y + height + 2.0f * dpiScale),
                    ToU32(P.TextPrimary, 0.85f), 1.5f * dpiScale);
    }

    dl->AddRect(pos, ImVec2(pos.x + width, pos.y + height), ToU32(P.Border), radius, 0, 1.0f);
}

void UiWidgets::DrawWaveform(const char* id, const float* bins, size_t count,
                             ImVec4 waveColor, bool showGateLine, float gateThreshDb,
                             ImVec2 size, float dpiScale, const char* cornerLabel) {
    (void)id;
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);

    const auto& P = Theme::Current();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rad = 14.0f * dpiScale;
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ToU32(P.BgInput), rad);

    const float midY = pos.y + size.y * 0.5f;
    dl->AddLine(ImVec2(pos.x + 12.0f, midY), ImVec2(pos.x + size.x - 12.0f, midY),
                ToU32(P.Border, 0.55f), 1.0f);
    dl->AddLine(ImVec2(pos.x + 12.0f, pos.y + size.y * 0.25f), ImVec2(pos.x + size.x - 12.0f, pos.y + size.y * 0.25f),
                ToU32(P.Border, 0.28f), 1.0f);
    dl->AddLine(ImVec2(pos.x + 12.0f, pos.y + size.y * 0.75f), ImVec2(pos.x + size.x - 12.0f, pos.y + size.y * 0.75f),
                ToU32(P.Border, 0.28f), 1.0f);

    if (showGateLine) {
        const float linThresh = std::pow(10.0f, gateThreshDb / 20.0f);
        const float h = std::clamp(std::sqrt(linThresh), 0.03f, 0.92f) * (size.y * 0.44f);
        dl->AddLine(ImVec2(pos.x + 10.0f, midY - h), ImVec2(pos.x + size.x - 10.0f, midY - h),
                    ToU32(P.Amber, 0.45f), 1.0f);
        dl->AddLine(ImVec2(pos.x + 10.0f, midY + h), ImVec2(pos.x + size.x - 10.0f, midY + h),
                    ToU32(P.Amber, 0.45f), 1.0f);
    }

    if (bins && count > 0) {
        const float padX = 14.0f * dpiScale;
        const float plotW = std::max(10.0f, size.x - padX * 2.0f);
        const float maxHalfH = size.y * 0.42f;
        const size_t barCount = std::min<size_t>(count, std::max<size_t>(32, static_cast<size_t>(plotW / (4.5f * dpiScale))));
        const float step = plotW / static_cast<float>(barCount);
        const float barW = std::max(2.0f * dpiScale, step * 0.56f);

        for (size_t i = 0; i < barCount; ++i) {
            const size_t srcIdx = (i * count) / barCount;
            const float peak = std::clamp(bins[srcIdx], 0.0f, 1.0f);
            const float amp = std::sqrt(peak);
            const float halfH = std::max(1.5f * dpiScale, amp * maxHalfH);
            const float x0 = pos.x + padX + static_cast<float>(i) * step;

            const float frac = static_cast<float>(i) / static_cast<float>(std::max<size_t>(1, barCount - 1));
            ImVec4 col = waveColor;
            if (P.animVis) {
                col = ImVec4(
                    P.VisualizerLeft.x + (P.VisualizerRight.x - P.VisualizerLeft.x) * frac,
                    P.VisualizerLeft.y + (P.VisualizerRight.y - P.VisualizerLeft.y) * frac,
                    P.VisualizerLeft.z + (P.VisualizerRight.z - P.VisualizerLeft.z) * frac,
                    1.0f);
            }
            if (peak > 0.92f)      col = P.Danger;
            else if (peak > 0.72f) col = P.VisualizerRight;

            dl->AddRectFilled(
                ImVec2(x0, midY - halfH),
                ImVec2(x0 + barW, midY + halfH),
                ToU32(col, 0.42f + 0.58f * amp),
                barW * 0.5f);
        }
    }

    if (cornerLabel && cornerLabel[0] != '\0') {
        dl->AddText(ImVec2(pos.x + 14.0f * dpiScale, pos.y + 10.0f * dpiScale),
                    ToU32(P.TextSecondary), cornerLabel);
    }

    dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ToU32(P.CardBorder), rad, 0, 1.0f);
}

} // namespace camscreen
