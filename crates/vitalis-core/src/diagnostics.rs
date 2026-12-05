//! Bounded in-memory ring of diagnostic events, drained as JSON lines.
//!
//! The ring holds events until the shell drains them. When it is full, the oldest event is dropped.
//! Every event carries a sequence number that never repeats, so a gap in the drained output marks
//! dropped events. The caller passes every timestamp in, so this module reads no clock, does no
//! file I/O and starts no threads.

use serde::Serialize;
use std::collections::VecDeque;

/// Severity of a diagnostic event. Serialized in lowercase, as in `"level":"warn"`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Level {
    Info,
    Warn,
    Error,
}

/// One recorded event. The declaration order of the fields is the order of the JSON keys.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
struct Event {
    seq: u64,
    wall_ms: i64,
    level: Level,
    code: String,
    message: String,
}

/// Bounded ring of diagnostic events waiting to be drained, kept in arrival order.
#[derive(Debug)]
pub struct Diagnostics {
    capacity: usize,
    events: VecDeque<Event>,
    next_seq: u64,
}

impl Diagnostics {
    /// Creates an empty ring that keeps at most `capacity` events. A capacity of zero is raised
    /// to one, so the newest event is always kept.
    pub fn new(capacity: usize) -> Self {
        Self {
            capacity: capacity.max(1),
            events: VecDeque::new(),
            next_seq: 0,
        }
    }

    /// Records one event stamped with `wall_ms`. A full ring drops its oldest event first.
    pub fn record(&mut self, level: Level, code: &str, message: &str, wall_ms: i64) {
        if self.events.len() == self.capacity {
            self.events.pop_front();
        }
        let seq = self.next_seq;
        // A u64 counter cannot realistically reach its maximum; saturate instead of wrapping.
        self.next_seq = self.next_seq.saturating_add(1);
        self.events.push_back(Event {
            seq,
            wall_ms,
            level,
            code: code.to_owned(),
            message: message.to_owned(),
        });
    }

    /// Returns every pending event as JSON lines, oldest first, and empties the ring. Each line is
    /// one JSON object terminated by `\n`. Sequence numbers keep counting across drains.
    pub fn drain_json_lines(&mut self) -> Vec<u8> {
        let mut out = Vec::new();
        for event in self.events.drain(..) {
            // The event holds only integers, a unit enum and strings, so serialization cannot fail.
            serde_json::to_writer(&mut out, &event).expect("diagnostic event serializes");
            out.push(b'\n');
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Parses every drained line as a JSON value, checking that each line is one object.
    fn parsed_lines(bytes: &[u8]) -> Vec<serde_json::Value> {
        std::str::from_utf8(bytes)
            .unwrap()
            .lines()
            .map(|line| serde_json::from_str(line).unwrap())
            .collect()
    }

    #[test]
    fn ring_never_holds_more_than_its_capacity() {
        let mut ring = Diagnostics::new(3);
        for n in 0..10 {
            ring.record(Level::Info, "tick", &format!("n={n}"), n);
        }
        assert_eq!(parsed_lines(&ring.drain_json_lines()).len(), 3);
    }

    #[test]
    fn full_ring_drops_the_oldest_event_first() {
        let mut ring = Diagnostics::new(3);
        for n in 0..5 {
            ring.record(Level::Warn, "tick", "", n);
        }
        let seqs: Vec<u64> = parsed_lines(&ring.drain_json_lines())
            .iter()
            .map(|event| event["seq"].as_u64().unwrap())
            .collect();
        assert_eq!(seqs, [2, 3, 4]);
    }

    #[test]
    fn drain_empties_the_ring_and_sequence_numbers_keep_counting() {
        let mut ring = Diagnostics::new(8);
        ring.record(Level::Info, "first", "", 1);
        assert_eq!(parsed_lines(&ring.drain_json_lines()).len(), 1);
        assert!(ring.drain_json_lines().is_empty());

        ring.record(Level::Info, "second", "", 2);
        let parsed = parsed_lines(&ring.drain_json_lines());
        assert_eq!(parsed[0]["seq"], 1);
        assert_eq!(parsed[0]["code"], "second");
    }

    #[test]
    fn each_line_is_one_json_object_with_the_documented_fields() {
        let mut ring = Diagnostics::new(4);
        ring.record(
            Level::Warn,
            "sensor_lost",
            "device unplugged",
            1_700_000_000_123,
        );
        let bytes = ring.drain_json_lines();
        assert!(bytes.ends_with(b"\n"));
        let text = std::str::from_utf8(&bytes).unwrap();
        assert_eq!(text.lines().count(), 1);
        let value: serde_json::Value = serde_json::from_str(text.trim_end()).unwrap();
        assert_eq!(
            value,
            serde_json::json!({
                "seq": 0,
                "wall_ms": 1_700_000_000_123_i64,
                "level": "warn",
                "code": "sensor_lost",
                "message": "device unplugged"
            })
        );
    }

    #[test]
    fn quotes_backslashes_and_newlines_are_escaped() {
        let mut ring = Diagnostics::new(4);
        let message = "say \"hi\" \\ path\nsecond line\tand\u{1}";
        ring.record(Level::Error, "bad\"code", message, 0);
        ring.record(Level::Info, "next", "ok", 1);

        let bytes = ring.drain_json_lines();
        let text = std::str::from_utf8(&bytes).unwrap();
        // The newline inside the message is escaped, so it does not split the line.
        assert_eq!(text.lines().count(), 2);
        let parsed = parsed_lines(&bytes);
        assert_eq!(parsed[0]["code"], "bad\"code");
        assert_eq!(parsed[0]["message"], message);
    }

    #[test]
    fn zero_capacity_keeps_the_newest_event() {
        let mut ring = Diagnostics::new(0);
        ring.record(Level::Info, "a", "", 0);
        ring.record(Level::Info, "b", "", 0);
        let parsed = parsed_lines(&ring.drain_json_lines());
        assert_eq!(parsed.len(), 1);
        assert_eq!(parsed[0]["code"], "b");
    }
}
