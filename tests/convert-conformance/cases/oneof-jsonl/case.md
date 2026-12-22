# oneof-jsonl

A oneof of an empty message, a message with fields and a string, with each member set,
a member set to its defaults, and none set. Pins SPEC 5.1 (only the member that is set
is written), 5.3 (one column for the oneof, just before its first member's, holding the
member's name; a message with no fields contributes no column; an unset message field
leaves its columns empty, but a set one with defaults does not).
