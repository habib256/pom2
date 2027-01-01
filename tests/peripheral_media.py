"""Where a guest test finds its disk or ROM: the POM2_* variable when it is set
(CI), else the tree, where tools/fetch_peripheral_test_media.py puts it."""
import json
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def find(env):
    """The file's path, or None when the test has to be skipped."""
    if os.environ.get(env):
        return Path(os.environ[env])
    for item in json.loads((ROOT / "tools/peripheral_test_media.json").read_text()):
        if item["env"] == env and (ROOT / item["path"]).is_file():
            return ROOT / item["path"]
    return None
