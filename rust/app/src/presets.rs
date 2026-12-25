use crate::Phosphor;
#[derive(Default)]
pub struct Presets {}
impl Phosphor {
    pub fn active_preset(&mut self) -> Option<usize> {
        None
    }
    pub fn step_preset(&mut self, _next: bool) {}
}
