//! Linux stand-in for `gpui::VisualTestAppContext`, which gpui only builds on
//! macOS and Windows. It wraps gpui's cross-platform `HeadlessAppContext` with
//! the real Linux text system, so layout and text shaping are real and a frame
//! is built into a GPUI scene. Nothing is rasterised: there is no renderer, so
//! `capture_screenshot` fails.
//!
//! Added locally for the hirsel-ui performance baseline; not upstream.
use std::time::Duration;

use anyhow::Result;

pub struct HeadlessTestCx {
    inner: gpui::HeadlessAppContext,
}

impl HeadlessTestCx {
    pub fn new() -> Self {
        let text_system = gpui_platform::current_platform(true).text_system();
        Self {
            inner: gpui::HeadlessAppContext::new(text_system),
        }
    }

    pub fn open_offscreen_window<V: gpui::Render + 'static>(
        &mut self,
        size: gpui::Size<gpui::Pixels>,
        build_root: impl FnOnce(&mut gpui::Window, &mut gpui::App) -> gpui::Entity<V>,
    ) -> Result<gpui::WindowHandle<V>> {
        self.inner.open_window(size, build_root)
    }

    /// The wrapped context, for gpui calls that take an `AppContext`.
    pub fn inner(&self) -> &gpui::HeadlessAppContext {
        &self.inner
    }

    pub fn run_until_parked(&self) {
        self.inner.run_until_parked();
    }

    pub fn advance_clock(&self, duration: Duration) {
        self.inner.advance_clock(duration);
    }

    pub fn update<R>(&mut self, f: impl FnOnce(&mut gpui::App) -> R) -> R {
        self.inner.update(f)
    }

    pub fn update_window<R>(
        &mut self,
        window: gpui::AnyWindowHandle,
        f: impl FnOnce(gpui::AnyView, &mut gpui::Window, &mut gpui::App) -> R,
    ) -> Result<R> {
        self.inner.update_window(window, f)
    }

    pub fn simulate_event<E: gpui::InputEvent>(&mut self, window: gpui::AnyWindowHandle, event: E) {
        self.update_window(window, |_, window, cx| {
            window.dispatch_event(event.to_platform_input(), cx);
        })
        .ok();
        self.run_until_parked();
    }

    pub fn simulate_keystrokes(&mut self, window: gpui::AnyWindowHandle, keystrokes: &str) {
        for keystroke in keystrokes.split(' ').filter(|k| !k.is_empty()) {
            if let Ok(parsed) = gpui::Keystroke::parse(keystroke) {
                self.update_window(window, |_, window, cx| {
                    window.dispatch_keystroke(parsed, cx);
                })
                .ok();
            }
        }
        self.run_until_parked();
    }
}
