"""Join packaged dynamic Water contact, protected impulses and completed GPU use."""
import argparse
import json
from pathlib import Path


ACTOR = "e3000000000000000000000000000002"
DRY_ACTOR = "e3000000000000000000000000000003"
FRAME_FIELDS = (
    "frame", "renderer", "backend", "view", "sourceTarget", "waterTarget",
    "waterRevision", "waterEpoch", "waterTick",
)


def collect(path, adapter):
    trajectories, marks, impulses = {}, {}, {}
    submitted, completed, admitted = [], set(), set()
    devices, dry_forces, wet_forces, validation = [], 0, 0, 0
    with path.open(encoding="utf-8", errors="replace") as source:
        for line in source:
            validation += "VUID-" in line
            if not line.startswith("WATER_NATIVE {"):
                continue
            row = json.loads(line[13:])
            kind = row.get("kind")
            if kind == "adapter-selected":
                devices.append((row.get("deviceUuid"), row.get("validationEnabled")))
            if kind == "view-admitted" and row.get("waterContacts") is True:
                admitted.add(tuple(row.get(key) for key in FRAME_FIELDS))
            if kind == "water-contacts-submitted":
                submitted.append(row)
            if kind == "water-contacts-completed" and int(row["observedEpoch"]) >= int(row["useEpoch"]) > 0:
                completed.add(tuple(row.get(key) for key in FRAME_FIELDS) + (row["frameSlot"],))
            if kind != "water-runtime-cpu-owners" or row.get("proofScope") != "AcceptedProtectedCpuPublication":
                continue
            actors = row.get("actors") or {}
            for step in (actors.get("completedProvider") or {}).get("steps", []):
                for force in step["forceTerms"]:
                    target = step["participants"][force["participantIndex"]]["actor"]["objectId"]
                    dry_forces += target == DRY_ACTOR
                    wet_forces += target == ACTOR
            for actor in (actors.get("contacts") or {}).get("rows", []):
                if actor["source"]["objectId"] != ACTOR:
                    continue
                trajectory = actor.get("latestDynamicTrajectory")
                if trajectory and trajectory["authority"] == "DynamicSolverSweep" and trajectory["completed"] is True:
                    trajectories[trajectory["nativeAuthoritySerial"]] = trajectory
                for mark in actor["observedMarks"]:
                    proof = mark["provider"]
                    if proof.get("authority") == "DynamicSolverSweep" and proof["completed"] is True and proof["commandId"] is None:
                        marks[(int(proof["providerTick"]), int(mark["sequence"]))] = mark
            for impulse in actors.get("contactImpulses", []):
                if (impulse["source"]["objectId"] == ACTOR and impulse["status"] == "Applied"
                        and impulse["commandId"] == "0" and int(impulse.get("nativeAuthoritySerial", "0")) > 0
                        and int(impulse["targetTime"]["tick"]) == int(impulse["sourceTime"]["tick"]) + 1):
                    impulses[(int(impulse["providerTick"]), int(impulse["sequence"]))] = impulse
    if devices != [(adapter, True)] or validation:
        raise ValueError(f"Validation owner mismatch or Vulkan errors: {devices!r}, {validation}")
    admitted_events = set()
    for row in submitted:
        frame_key = tuple(row.get(key) for key in FRAME_FIELDS)
        if frame_key not in admitted or frame_key + (row["frameSlot"],) not in completed:
            continue
        for event in row["events"]:
            if event["objectId"] == ACTOR:
                admitted_events.add((int(event["providerTick"]), int(event["sequence"])))
    splashes = [mark for mark in marks.values() if mark["kind"] == "Splash"]
    exact = [key for key in marks.keys() & impulses.keys() & admitted_events
             if marks[key]["provider"]["nativeAuthoritySerial"] == impulses[key]["nativeAuthoritySerial"]]
    return {
        "exactDynamicSweeps": len(trajectories),
        "clippedSweeps": sum(0 < row["sweepEndFraction"] < 1 for row in trajectories.values()),
        "dynamicMarks": len(marks),
        "splashMarks": len(splashes),
        "strongestSplashIntensity": max((row["intensity"] for row in splashes), default=None),
        "wetForceTerms": wet_forces,
        "dryForceTerms": dry_forces,
        "submittedCompletedAndMarkedEvents": len(marks.keys() & admitted_events),
        "appliedAndCompletedEvents": sorted(exact),
        "validationErrors": validation,
        "displayedSplashHeight": None,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    args = parser.parse_args()
    plan = json.loads((args.root / "dynamic-replay.json").read_text(encoding="utf-8-sig"))
    results = {}
    for run in plan["runs"]:
        case = run["case"]
        if run["failure"] or run["runtime"]["exitCode"] != 0 or run["runtime"]["forced"]:
            results[case] = {"status": "Unverified", "reason": run["failure"] or "Owned runtime exit"}
            continue
        result = collect(args.root / case / "Runtime" / "stderr.log", plan["adapterUuid"])
        scoped = (result["exactDynamicSweeps"] > 0 and result["splashMarks"] > 0
                  and result["submittedCompletedAndMarkedEvents"] > 0
                  and result["wetForceTerms"] > 0 and result["dryForceTerms"] == 0)
        results[case] = {"status": "ObservedDynamicContactAndGpuFence" if scoped else "Unverified", **result}
    report = {"runs": results, "scope": "Paired authored dynamic dives. Displayed splash height is unqualified."}
    target = args.root / "dynamic-score.json"
    target.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(target)


if __name__ == "__main__":
    main()
