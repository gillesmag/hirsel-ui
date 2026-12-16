use rune::tooling::HeadlessStepperConfig;
use rune::{App, AppSpec, Color, Cx, El, Key, KeyEvent, Mods, col, row, text};
include!("model.inc");

fn view(s: &Palette, _: &mut Cx<Palette>) -> El {
    let line = |content: String, bg| {
        row()
            .size(472., 33.)
            .radius(5.)
            .fill(Color::srgb(bg))
            .child(
                text(content)
                    .font(rune::tok::type_::BODY)
                    .color(Color::srgb(0xededed))
                    .ml(10.)
                    .mt(8.),
            )
    };
    let mut list = col()
        .size(500., 382.)
        .radius(16.)
        .fill(Color::srgb(0x101010))
        .child(line(s.field(), 0x050505).mt(14.).ml(14.).mb(12.));
    for (i, label) in s.rows().iter().enumerate() {
        let color = if i == 0 && s.open { 0x252525 } else { 0x101010 };
        list = list.child(line(label.to_string(), color).ml(14.));
    }
    col()
        .w_full()
        .h_full()
        .center()
        .fill(Color::srgb(0x050505))
        .child(list)
}

fn main() -> Result<(), String> {
    let out = std::path::PathBuf::from(std::env::args_os().nth(1).unwrap());
    let app = App::new(AppSpec {
        on_key: Some(|state: &mut Palette, event, _| match &event.key {
            Key::Text(s) => state.press(event.mods.cmd, s),
            Key::Escape => state.press(false, "escape"),
            _ => false,
        }),
        ..AppSpec::new("Palette", (540., 422.), Palette::default, view)
    });
    let mut driver = app.headless_stepper(HeadlessStepperConfig::default())?;
    for (i, batch) in ["", "Kt", "h", "e", "me", "!"].iter().enumerate() {
        for c in batch.chars() {
            let key = if c == '!' {
                Key::Escape
            } else {
                Key::Text(c.to_ascii_lowercase().to_string().into())
            };
            driver.runtime_mut().key(KeyEvent {
                key,
                mods: Mods {
                    cmd: c == 'K',
                    logo: c == 'K',
                    ..Mods::default()
                },
            });
        }
        // Advance the virtual clock through Rune’s default insertion/removal
        // motion before the static comparison. This is not a latency sample.
        driver.step_frames(30)?;
        let frame = driver.read_rgba_buffer()?;
        assert_eq!(
            driver.state().field(),
            ["self", "t", "th", "the", "theme", "self"][i]
        );
        let png = rune::FramePixels {
            width: frame.width,
            height: frame.height,
            scale: 1.0,
            rgba: frame.bytes.into(),
        }
        .to_png()
        .unwrap();
        std::fs::write(out.join(format!("rune-{i}.png")), png).unwrap();
    }
    driver.finish()
}
