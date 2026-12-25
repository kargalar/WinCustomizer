#pragma once
#include "core/d2d_renderer.h"
#include "modules/notification_manager.h"
#include <memory>
#include <vector>
#include <windows.h>

class NotificationToast {
public:
    static NotificationToast& Instance();

    void Show(const NotificationItem& item);
    void DismissAll();
    void RefreshTheme();
    void Shutdown();

private:
    NotificationToast() = default;

    struct ToastCard {
        HWND hwnd = nullptr;
        D2DRenderer d2d;
        NotificationItem item;
        ComPtr<ID2D1Bitmap> imageBmp;
        bool imageLoaded = false;

        int durationMs = 5000;
        int remainingMs = 5000;
        bool hovered = false;
        bool hoverClose = false;
        bool trackingMouse = false;
        D2D1_RECT_F closeRect{};
        int heightDip = 94;
    };

    void EnsureClassRegistered();
    void Relayout();
    void DismissCard(ToastCard* card);
    void PaintCard(ToastCard* card);
    void HandleClick(ToastCard* card, float x, float y);

    static LRESULT CALLBACK CardWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool m_classRegistered = false;
    std::vector<std::unique_ptr<ToastCard>> m_cards;
};
