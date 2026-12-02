"""Build the project's original, monochrome 24-unit SVG icon set (stdlib only)."""
from pathlib import Path
import hashlib
import json
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
# Authored geometric paths, not imported from an icon/font package.
ICONS = {
    "pause": ("Pause", '<path d="M8 5v14M16 5v14" stroke-width="3"/>'),
    "resume": ("Resume", '<path d="m8 4 12 8-12 8Z"/>'),
    "exit": ("Leave game", '<path d="M13 4H5v16h8M10 12h11m-4-4 4 4-4 4"/>'),
    "retry": ("Play again", '<path d="M4 8a8.5 8.5 0 1 1-.2 7M4 3.5V8h4.5"/>'),
    "home": ("Home", '<path d="m3 10 9-7 9 7M5.5 8.5V21h4.25v-7h4.5v7h4.25V8.5"/>'),
    "menu": ("Menu", '<path d="M4 6h16M4 12h16M4 18h16"/>'),
    "back": ("Back", '<path d="m9 4-5 5 5 5M4 9h10a6 6 0 0 1 6 6v4"/>'),
    "settings": ("Settings", '<path d="M3 6h3m4 0h11M3 12h11m4 0h3M3 18h5m4 0h9"/><circle cx="8" cy="6" r="2"/><circle cx="16" cy="12" r="2"/><circle cx="10" cy="18" r="2"/>'),
    "shop": ("Shop", '<rect x="4.5" y="7.5" width="15" height="14" rx="2"/><path d="M8.5 8V6a3.5 3.5 0 0 1 7 0v2"/>'),
    "hold": ("Hold piece", '<path d="M3.5 15v6h17v-6M8 3.5h8v4h-4v4H8Z"/>'),
    "rotate_cw": ("Rotate clockwise", '<path d="M20 9a8.5 8.5 0 1 0 .2 5.4M15.5 9H20V4.5M9 9h6v6H9Z"/>'),
    "rotate_ccw": ("Rotate counterclockwise", '<g transform="translate(24 0) scale(-1 1)"><path d="M20 9a8.5 8.5 0 1 0 .2 5.4M15.5 9H20V4.5M9 9h6v6H9Z"/></g>'),
    "rotate_180": ("Half turn", '<path d="M4 9a8.5 8.5 0 0 1 15-2M19 3v4h-4M20 15a8.5 8.5 0 0 1-15 2M5 21v-4h4M9.5 9.5h5v5h-5Z"/>'),
    "move_left": ("Move left", '<path d="M20 12H4m6-6-6 6 6 6"/>'),
    "move_right": ("Move right", '<path d="M4 12h16m-6-6 6 6-6 6"/>'),
    "soft_drop": ("Soft drop", '<path d="M12 3v15m-6-6 6 6 6-6"/>'),
    "hard_drop": ("Hard drop", '<path d="m6 4 6 6 6-6M6 10l6 6 6-6M4 21h16"/>'),
    "sound_on": ("Sound on", '<path d="M3 10h4l5-4v12l-5-4H3ZM16 8.5a5 5 0 0 1 0 7M18.5 5.5a9 9 0 0 1 0 13"/>'),
    "sound_off": ("Sound off", '<path d="M3 10h4l5-4v12l-5-4H3ZM16 9l6 6m0-6-6 6"/>'),
    "music_on": ("Music on", '<path d="M9 18V5l11-2v13M9 8l11-2"/><ellipse cx="6.5" cy="18" rx="2.5" ry="1.75" fill="#000000" stroke="none"/><ellipse cx="17.5" cy="16" rx="2.5" ry="1.75" fill="#000000" stroke="none"/>'),
    "music_off": ("Music off", '<path d="M9 18V5l11-2v13M9 8l11-2M3 3l18 18"/><ellipse cx="6.5" cy="18" rx="2.5" ry="1.75" fill="#000000" stroke="none"/><ellipse cx="17.5" cy="16" rx="2.5" ry="1.75" fill="#000000" stroke="none"/>'),
    "sfx": ("Sound effects", '<circle cx="12" cy="12" r="2.5"/><path d="M12 3v4m0 10v4M3 12h4m10 0h4M5.5 5.5l2.8 2.8m7.4 7.4 2.8 2.8M5.5 18.5l2.8-2.8m7.4-7.4 2.8-2.8"/>'),
    "vibration": ("Vibration", '<rect x="8" y="3.5" width="8" height="17" rx="2"/><path d="m4.5 7-2 3 2 3-2 3m17-9 2 3-2 3 2 3M11 17.5h2"/>'),
    "vibration_off": ("Vibration off", '<rect x="8" y="3.5" width="8" height="17" rx="2"/><path d="M3 3l18 18M11 17.5h2"/>'),
    "language": ("Language", '<circle cx="12" cy="12" r="9"/><ellipse cx="12" cy="12" rx="4" ry="9"/><path d="M3.5 9h17m-17 6h17"/>'),
    "confirm": ("Confirm", '<path d="m4.5 12.5 5 5 10-11"/>'),
    "cancel": ("Cancel", '<path d="m6 6 12 12M18 6 6 18"/>'),
    "coin": ("Game coins", '<circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="5.5"/>'),
    "trophy": ("Trophy", '<path d="M7 3.5h10v6a5 5 0 0 1-10 0ZM7 5H3v3a4 4 0 0 0 4 4m10-7h4v3a4 4 0 0 1-4 4M12 15v5m-4 1h8"/>'),
    "pb": ("Personal best", '<circle cx="12" cy="9" r="5.5"/><path d="m8 13-2 8 6-3 6 3-2-8m-6-4 1.4 1.4 2.8-2.8"/>'),
    "timer": ("Timer", '<circle cx="12" cy="14" r="7.5"/><path d="M9 2.5h6M12 3v3m6 1 2-2M12 10v4l3 2"/>'),
    "lines": ("Lines cleared", '<path d="M3 5h18M3 12h18M3 19h18M8 3.5v3M15 10.5v3M8 17.5v3"/>'),
    "level": ("Level", '<path d="M4 20v-5h4v5m2 0V10h4v10m2 0V4h4v16M3 21h18"/>'),
    "score": ("Score", '<path d="m12 3 2.7 5.5 6.1.9-4.4 4.3 1 6.1-5.4-2.9-5.4 2.9 1-6.1-4.4-4.3 6.1-.9Z"/>'),
    "next": ("Next piece", '<rect x="4" y="3.5" width="4" height="4" rx="0.6"/><rect x="8" y="3.5" width="4" height="4" rx="0.6"/><rect x="8" y="7.5" width="4" height="4" rx="0.6"/><path d="M4 17h16m-5-5 5 5-5 5"/>'),
    "combo": ("Combo", '<rect x="4" y="7" width="10" height="7" rx="3.5" transform="rotate(-35 9 10.5)"/><rect x="10" y="10" width="10" height="7" rx="3.5" transform="rotate(-35 15 13.5)"/>'),
    "mode_solo": ("Solo", '<circle cx="12" cy="7" r="3.5"/><path d="M5 21v-2a7 7 0 0 1 14 0v2"/>'),
    "mode_cpu": ("CPU opponent", '<rect x="6" y="6" width="12" height="12" rx="2"/><rect x="9.5" y="9.5" width="5" height="5" rx="0.5"/><path d="M9 3v3m6-3v3M9 18v3m6-3v3M3 9h3m-3 6h3m12-6h3m-3 6h3"/>'),
    "mode_online": ("Online match", '<circle cx="12" cy="12" r="7.5"/><circle cx="5" cy="5" r="2"/><circle cx="19" cy="5" r="2"/><circle cx="12" cy="21" r="1.5"/><path d="m6.5 6.5 4 4m7-4-4 4M12 14v5"/><circle cx="12" cy="12" r="2"/>'),
    "mode_team": ("Team match", '<circle cx="7" cy="6" r="2.5"/><circle cx="17" cy="6" r="2.5"/><path d="M2.5 15v-1a4.5 4.5 0 0 1 7-3.7m12 4.7v-1a4.5 4.5 0 0 0-7-3.7M7 21v-1a5 5 0 0 1 10 0v1"/><circle cx="12" cy="13" r="2.5"/>'),
    "mode_p2p": ("Direct peer match", '<rect x="2.5" y="8" width="5" height="8" rx="1.5"/><rect x="16.5" y="8" width="5" height="8" rx="1.5"/><path d="M9 8h6l-2-2m2 10H9l2 2"/>'),
    "mode_sprint": ("Sprint", '<path d="M5 22V3m0 1h14v10H5"/><path d="M5 4h4.7v5H5Zm9.3 0H19v5h-4.7ZM9.7 9h4.6v5H9.7Z" fill="#000000" stroke="none"/>'),
    "mode_ultra": ("Timed score challenge", '<path d="M6 3h12M6 21h12M7 3v3l10 12v3M17 3v3L7 18v3m2-2h6"/>'),
    "mode_challenge": ("Challenge", '<path d="m2.5 21 6-9 4 5 3-4 6 8ZM15.5 13V3h5l-2 2 2 2h-5"/>'),
    "tutorial": ("Tutorial", '<path d="M12 6C9 3.5 5.5 3 3 4v15c3-1 6-.5 9 2 3-2.5 6-3 9-2V4c-2.5-1-6-.5-9 2Zm0 0v15M6 8h3m-3 4h3m6-4h3m-3 4h3"/>'),
    "info": ("Information", '<circle cx="12" cy="12" r="9"/><circle cx="12" cy="7.5" r="0.9" fill="#000000" stroke="none"/><path d="M12 11v6"/>'),
    "help": ("Help", '<circle cx="12" cy="12" r="9"/><path d="M9.3 8.7a2.7 2.7 0 1 1 4.3 2.2c-1.2.7-1.6 1.2-1.6 2.6"/><circle cx="12" cy="17" r="0.9" fill="#000000" stroke="none"/>'),
    "warning": ("Warning", '<path d="m12 3 10 18H2ZM12 9v5"/><circle cx="12" cy="17.5" r="0.9" fill="#000000" stroke="none"/>'),
    "lock": ("Locked", '<rect x="5.5" y="10" width="13" height="11" rx="2"/><path d="M8 10V7a4 4 0 0 1 8 0v3M12 14v3"/>'),
    "item_haste": ("Gravity up", '<circle cx="12" cy="12" r="9"/><path d="m8 7 4 4 4-4m-8 6 4 4 4-4"/>'),
    "item_slow": ("Gravity down", '<circle cx="12" cy="12" r="9"/><path d="M12 6.5V12l4 2"/>'),
    "item_obscure": ("Hide next-piece preview", '<path d="M3 12c2.3-4 5.3-6 9-6s6.7 2 9 6c-2.3 4-5.3 6-9 6s-6.7-2-9-6Z"/><circle cx="12" cy="12" r="2.5"/><path d="M4 21 20 3"/>'),
}


def main():
    ROOT.mkdir(parents=True, exist_ok=True)
    manifest = {"version": 1, "viewBox": [0, 0, 24, 24], "strokeWidth": 1.75,
                "tint": "source-alpha", "icons": []}
    for name, (label, shapes) in ICONS.items():
        document = (f'<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24">\n'
                    f'  <title>{label}</title>\n'
                    f'  <g fill="none" stroke="#000000" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round">\n'
                    f'    {shapes}\n  </g>\n</svg>\n')
        ET.fromstring(document)
        output = ROOT / (name + ".svg")
        output.write_text(document, encoding="utf-8", newline="\n")
        manifest["icons"].append({"name": name, "file": output.name, "description": label,
                                  "sha256": hashlib.sha256(document.encode()).hexdigest()})
    (ROOT / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Generated {len(ICONS)} original SVG icons and manifest.")


if __name__ == "__main__":
    main()
