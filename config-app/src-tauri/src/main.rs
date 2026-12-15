#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

fn main() {
    kbm_xinput_control_lib::run();
}
