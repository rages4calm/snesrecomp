"""tools/grow_native.py: recipe edits, the exit report, and stopping on a failed run."""
import pathlib
import sys

import pytest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
from tools import grow_native

tomllib = pytest.importorskip("tomllib")


def test_profiles_are_added_before_tables_and_merged():
    recipe = 'schema = 1\naot_resume = true\n\n[emitter]\nmax_nodes = 3\n'
    once = grow_native.with_profiles(recipe, ["captures/a.json"])
    twice = grow_native.with_profiles(once, ["captures/a.json", "captures/b.json"])
    data = tomllib.loads(twice)
    assert data == {"schema": 1, "aot_resume": True, "emitter": {"max_nodes": 3},
                    "historical_profiles": ["captures/a.json", "captures/b.json"]}
    assert twice.count("historical_profiles =") == 1


def test_a_hand_written_profile_list_is_kept():
    recipe = 'schema = 1\nhistorical_profiles = ["mine.json"] # played by hand\nregion_paced = true'
    data = tomllib.loads(grow_native.with_profiles(recipe, ["captures/a.json"]))
    assert data["historical_profiles"] == ["mine.json", "captures/a.json"]
    assert data["region_paced"] is True


def test_share_reads_the_exit_report():
    log = ('noise\n{"snesrecomp_processor":{"processor":"S-CPU","native":30,"interpreted":10,'
           '"idle_replayed":60}}\n')
    assert grow_native.share(log) == {"native": 30, "work": 40, "total": 100}
    assert grow_native.share("no report") is None
