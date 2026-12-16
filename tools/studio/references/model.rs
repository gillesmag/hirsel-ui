// Deliberately small reference scene. Shares input, data and dimensions
// across renderers, not the Workbench's networking or application model.
#[derive(Default)]
pub struct Palette {
    open: bool,
    query: String,
}

impl Palette {
    pub fn press(&mut self, cmd: bool, key: &str) -> bool {
        if cmd && key == "k" {
            self.open = true;
            self.query.clear();
        } else if key == "escape" {
            self.open = false;
        } else if self.open && key.len() == 1 && !cmd {
            self.query.push_str(key);
        } else {
            return false;
        }
        true
    }

    pub fn field(&self) -> String {
        if !self.open {
            return "self".into();
        }
        if self.query.is_empty() {
            return "Search commands".into();
        }
        self.query.clone()
    }

    pub fn rows(&self) -> Vec<&'static str> {
        if !self.open {
            return vec!["Hirsel expression"];
        }
        [
            "Settings",
            "Pair a device",
            "Local machine",
            "Field recordings",
            "Transcribed",
            "New tab",
            "Close tab",
            "Pin tab",
            "Light theme",
        ]
        .into_iter()
        .filter(|s| s.to_lowercase().contains(&self.query))
        .collect()
    }
}
