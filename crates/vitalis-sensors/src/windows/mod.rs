//! Windows samplers: counters and sensors read through the Win32 APIs.

pub mod battery;
pub mod cpu;
pub mod disk;
pub mod fps_etw;
pub mod gpu;
pub mod latency;
pub mod memory;
pub mod network;
pub mod processes;
pub mod thermal;
