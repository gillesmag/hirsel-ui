use gpui::{
    AppContext as _, Context, FocusHandle, InteractiveElement as _, IntoElement, KeyDownEvent,
    ParentElement as _, Render, Styled as _, Window, div, px, rgb, size,
};
use gpui_visual_tests::{Backdrop, Frame, ScaleFactor, SceneRenderer, SceneSpec, Variant};
include!("model.inc");

struct Panel {
    palette: Palette,
    focus: FocusHandle,
}

impl Render for Panel {
    fn render(&mut self, _: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let line = |label: String, bg| {
            div()
                .w(px(472.))
                .h(px(33.))
                .rounded(px(5.))
                .bg(rgb(bg))
                .pl(px(10.))
                .flex()
                .items_center()
                .text_color(rgb(0xededed))
                .child(label)
        };
        let mut list = div()
            .w(px(500.))
            .h(px(382.))
            .rounded(px(16.))
            .p(px(14.))
            .bg(rgb(0x101010))
            .child(line(self.palette.field(), 0x050505).mb(px(12.)));
        for (i, label) in self.palette.rows().iter().enumerate() {
            let color = if i == 0 && self.palette.open {
                0x252525
            } else {
                0x101010
            };
            list = list.child(line(label.to_string(), color));
        }
        div()
            .track_focus(&self.focus)
            .on_key_down(cx.listener(|view, event: &KeyDownEvent, _, cx| {
                let key = &event.keystroke;
                if view.palette.press(key.modifiers.platform, &key.key) {
                    cx.notify();
                }
            }))
            .size_full()
            .flex()
            .items_center()
            .justify_center()
            .bg(rgb(0x050505))
            .child(list)
    }
}

fn main() -> anyhow::Result<()> {
    let out = std::path::PathBuf::from(std::env::args_os().nth(1).unwrap());
    let scene = SceneSpec::new(
        "palette",
        "Open, filter and dismiss",
        size(px(540.), px(422.)),
        |_, window, cx| {
            let view = cx.new(|cx| Panel {
                palette: Palette::default(),
                focus: cx.focus_handle(),
            });
            view.update(cx, |v, cx| v.focus.focus(window, cx));
            view.into()
        },
    )
    .with_frames(vec![
        Frame::new("editor", |_| Ok(())),
        Frame::new("open", |f| {
            f.press_key("cmd-k")?;
            f.press_key("t")
        }),
        Frame::new("th", |f| f.press_key("h")),
        Frame::new("the", |f| f.press_key("e")),
        Frame::new("theme", |f| {
            f.press_key("m")?;
            f.press_key("e")?;
            f.update_view(|v: &mut Panel, _, _| assert_eq!(v.palette.field(), "theme"))
        }),
        Frame::new("close", |f| {
            f.press_key("escape")?;
            f.update_view(|v: &mut Panel, _, _| assert_eq!(v.palette.field(), "self"))
        }),
    ]);
    let variant = Variant {
        scale: ScaleFactor(1.),
        backdrop: Backdrop::Dark,
    };
    let images = SceneRenderer::new()?.render(&scene, variant)?;
    for (i, image) in images.into_iter().enumerate() {
        image.image.save(out.join(format!("gpui-{i}.png")))?;
    }
    Ok(())
}
