// Whether a popover leaves with the system transition (ADR 0023). Pure, so the rule is tested without a window.
enum PopoverMotion {
    /// A close started by the system, that is, a click outside the popover. `clicked` is the indicator of the item
    /// under the pointer, nil for none, and `open` is the indicator of the popover. A click on another item switches
    /// at once; less motion requested turns every transition off.
    static func animatesDismissal(clicked: String?, open: String, reduceMotion: Bool) -> Bool {
        guard !reduceMotion else { return false }
        return clicked == nil || clicked == open
    }
}
