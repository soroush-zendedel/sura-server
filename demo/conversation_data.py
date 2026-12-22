"""Shared dialogue data for the standalone conversation and presentation demos."""

# (persona, emotion, spoken text, silence after this line in milliseconds)
BUS_STOP_DIALOGUE = (
    ("sura", "curious", "Excuse me, is this where the bus downtown stops?", 220),
    ("default", "neutral", "Yeah. I'm waiting for it too.", 350),
    ("sura", "embarassed", "I've been standing across the street for fifteen minutes. I was so proud of myself for getting here early.", 450),
    ("default", "neutral", "I got on over there last week. Didn't figure it out till the driver told me it was the last stop.", 230),
    ("sura", "amused", "Okay, that actually makes me feel a lot better.", 220),
    ("default", "neutral", "Glad somebody got something out of it.", 600),
    ("sura", "gently", "Here, come a little closer. Your shoulder's getting soaked.", 260),
    ("default", "neutral", "Oh, I'm fine. It'll be here in a minute.", 180),
    ("sura", "playfully", "You trust the bus more than I do. Come on, there's room.", 420),
    ("default", "neutral", "All right. Thanks.", 0),
)
