"""Offline exact receipt joins; never launches a host or promotes optical marks to Applied.
Usage: python Tests/Tools/Water/score_water_interaction.py --log <stderr.log> --output <fresh.json>
Optional --control <water-kinematic-control-BOOT.json> binds real managed admissions.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path

FRAME = ("frame", "renderer", "backend", "view", "sourceTarget", "waterTarget",
         "waterRevision", "waterEpoch", "waterTick")

def integer(value):
    if isinstance(value, bool) or not str(value).isdigit():
        raise ValueError("Invalid native integer")
    return int(value)

def key(mark):
    source, provider = mark["source"], mark["provider"]
    world, frame = provider["world"], provider["frame"]
    return (source["objectId"], integer(source["objectGeneration"]),
            integer(source["interactionGeneration"]), integer(world["id"]),
            integer(world["generation"]), integer(frame["id"]),
            integer(frame["generation"]), integer(provider["providerTick"]),
            integer(mark["sequence"]), integer(mark["waterTime"]["epoch"]),
            integer(source["sceneGeneration"]))

def event_key(event, row):
    return (event["objectId"], integer(event["objectGeneration"]),
            integer(event["componentGeneration"]), integer(event["worldId"]),
            integer(event["worldGeneration"]), integer(event["physicsFrameId"]),
            integer(event["physicsFrameGeneration"]), integer(event["providerTick"]),
            integer(event["sequence"]), integer(row["waterEpoch"]))

def collect(rows, control=None):
    marks, submitted, completed, admitted = {}, [], set(), set()
    publications = {}
    validation = 0
    for row in rows:
        kind = row.get("kind")
        if kind == "view-admitted" and row.get("waterContacts") is True:
            admitted.add(tuple(row.get(k) for k in FRAME))
        if kind == "water-contacts-submitted":
            submitted.append(row)
        if (kind == "water-contacts-completed" and
                integer(row["observedEpoch"]) >= integer(row["useEpoch"]) > 0):
            completed.add(tuple(row.get(k) for k in FRAME) + (row["frameSlot"],))
        if kind != "water-runtime-cpu-owners" or row.get("proofScope") != "AcceptedProtectedCpuPublication":
            continue
        for actor in ((row.get("actors") or {}).get("contacts") or {}).get("rows", []):
            for mark in actor.get("observedMarks", []):
                proof = mark["provider"]
                if proof.get("completed") is not True or integer(proof.get("nativeAuthoritySerial", 0)) == 0:
                    continue
                # Retained optical observations are not solver application receipts.
                if mark.get("proofScope") != "ObservedOpticalOnly" or mark.get("applied") is not False:
                    continue
                identity = key(mark)
                if identity in marks and marks[identity] != mark:
                    raise ValueError("Conflicting immutable native mark identity")
                marks[identity] = mark
                publication = (identity[:10], integer(row["publicationRevision"]),
                               integer(row["waterTime"]["epoch"]), integer(row["waterTime"]["tick"]))
                publications.setdefault(publication, set()).add(identity)
    joined = set()
    for row in submitted:
        owner = tuple(row.get(k) for k in FRAME)
        if owner not in admitted or owner + (row["frameSlot"],) not in completed:
            continue
        for event in row["events"]:
            identity = event_key(event, row)
            publication = (identity, integer(row["waterRevision"]),
                           integer(row["waterEpoch"]), integer(row["waterTick"]))
            candidates = publications.get(publication, set())
            if len(candidates) > 1:
                raise ValueError("Ambiguous scene owner for a native event")
            joined.update(candidates)
    commands = set()
    if control is not None:
        # Accepted command IDs do not establish completion. Bind them only to
        # the native completed proof above, retaining requested/effective tick.
        for command in control.get("commands", []):
            receipt = command.get("nativeAdmission") or {}
            if receipt.get("status") == "Accepted":
                if integer(receipt["commandId"]) == 0 or integer(receipt["effectiveTick"]) != integer(command["requestedEffectiveTick"]):
                    raise ValueError("Unqualified managed command admission")
                body, identity = control["providerBodyHandle"], control["identity"]
                object_id = (integer(identity["objectIdFirst"]).to_bytes(8,"little") + integer(identity["objectIdSecond"]).to_bytes(8,"little")).hex()
                commands.add((str(receipt["commandId"]), integer(receipt["effectiveTick"]), object_id,
                              integer(identity["objectGeneration"]), integer(identity["componentGeneration"]),
                              integer(body["worldId"]), integer(body["worldGeneration"]),
                              integer(command["waterAtEnqueue"]["sceneGeneration"])))
    managed = [identity for identity in joined if
               (str(marks[identity]["provider"].get("commandId")), identity[7], *identity[:5], identity[10]) in commands]
    return {"observedOpticalMarks": len(marks), "completedNativeOpticalMarks": len(joined),
            "managedAcceptedAndNativeCompletedMarks": len(managed),
            "joinedMarks": [{"owner": list(identity), "kind": marks[identity]["kind"],
                             "nativeAuthoritySerial": marks[identity]["provider"]["nativeAuthoritySerial"],
                             "commandId": marks[identity]["provider"].get("commandId"),
                             "intensity": marks[identity]["intensity"]} for identity in sorted(joined)],
            "physicalImpulseGrade": "Unverified", "displayedHeightGrade": "Unverified",
            "retirementRaceGrade": "Unverified", "validationErrors": validation,
            "scope": "Exact admitted/submitted/completed native optical owners. No physical Applied or displayed-pixel claim."}

def sampling(checkpoint, points, points_hash):
    """Check copied query bytes independently of the fixture's own grade labels."""
    if (checkpoint.get("fixtureId") != "water-interaction-native-sampling-v1" or
            checkpoint.get("status") != "Collected" or checkpoint.get("pointsSha256") != points_hash or
            checkpoint.get("abiVersion") != 1 or checkpoint.get("nativeAbiVersion") != 1):
        raise ValueError("Sampling checkpoint identity/status/ABI/hash mismatch")
    cohorts = [c for c in checkpoint["attempts"] if c.get("coherent") is True]
    if len(cohorts) != 3 or checkpoint["scenario"] != points["scene"]:
        raise ValueError("Incomplete original sampling cohorts")
    initial = cohorts[0]["publication"]
    previous = None
    for index, cohort in enumerate(cohorts):
        stamp = cohort["publication"]
        if (cohort["readStatus"] != "Success" or integer(stamp["sceneGeneration"]) == 0 or
                integer(stamp["epoch"]) == 0 or stamp["sceneGeneration"] != initial["sceneGeneration"] or
                stamp["epoch"] != initial["epoch"] or
                integer(stamp["tick"]) - integer(initial["tick"]) < index * 900 or
                len(cohort["rows"]) != len(points["points"])):
            raise ValueError("Incoherent actual native clock span")
        if (not math.isfinite(stamp["seconds"]) or stamp["seconds"] < 0 or
                (previous and (integer(stamp["tick"]) <= integer(previous["tick"]) or stamp["seconds"] <= previous["seconds"]))):
            raise ValueError("Non-increasing actual native clock")
        previous = stamp
        for row, point in zip(cohort["rows"], points["points"]):
            position = point["position"]
            if (row["id"] != point["id"] or row["status"] != "Success" or
                    row["domain"] != point["domain"] or row["publication"] != stamp or
                    type(row["wet"]) is not bool or row["wet"] != point["authoredExpectedWet"] or
                    row["requested"]["cell"] != [position["cell"][axis] for axis in ("x", "y", "z")] or
                    row["requested"]["offsetMetres"] != position["offsetMetres"]):
                raise ValueError("Original point/native classification mismatch")
            if row["wet"]:
                body = row["surface"]
                if (not body or body["bodyId"] != "e3000000000000000000000000000001" or
                        body["sceneGeneration"] != stamp["sceneGeneration"] or body["bottomDepthMetres"] != 4 or
                        any(integer(body[k]) == 0 for k in ("objectGeneration", "componentGeneration", "authoredRevision", "transformRevision"))):
                    raise ValueError("Wet native body/depth owner mismatch")
                for vector in (body["normal"], body["surfaceVelocityMetresPerSecond"], body["meanCurrentMetresPerSecond"], body["surfacePosition"]["offsetMetres"]):
                    if len(vector) != 3 or not all(math.isfinite(v) for v in vector):
                        raise ValueError("Nonfinite copied native sample")
                if abs(sum(v*v for v in body["normal"]) - 1) > 1e-6:
                    raise ValueError("Invalid copied native normal")
    return {"managedQueryGrade": "ObservedCopiedNativeClassification",
            "nativeClockGrade": "ObservedNative1800TickSpan", "cohorts": 3,
            "pointsPerCohort": len(points["points"]), "visibleHeightNormalGrade": "Unverified",
            "retirementRaceGrade": "Unverified", "nativeOutputGrade": "Unverified"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--log", type=Path)
    group.add_argument("--sampling", type=Path)
    parser.add_argument("--points", type=Path)
    parser.add_argument("--control", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    if args.sampling:
        if not args.points:
            parser.error("--sampling requires exact original --points")
        raw_points = args.points.read_bytes()
        result = sampling(json.loads(args.sampling.read_text(encoding="utf-8-sig")),
                          json.loads(raw_points), hashlib.sha256(raw_points).hexdigest())
        result["checkpointSha256"] = hashlib.sha256(args.sampling.read_bytes()).hexdigest()
        with args.output.open("x", encoding="utf-8") as target:
            json.dump(result, target, indent=2)
            target.write("\n")
        return
    raw = args.log.read_bytes()
    lines = raw.decode("utf-8", errors="replace").splitlines()
    rows = [json.loads(line[13:]) for line in lines if line.startswith("WATER_NATIVE {")]
    result = collect(rows, json.loads(args.control.read_text(encoding="utf-8-sig")) if args.control else None)
    result["validationErrors"] = sum("VUID-" in line for line in lines)
    result["logSha256"] = hashlib.sha256(raw).hexdigest()
    if result["validationErrors"]:
        raise ValueError("Vulkan validation errors retained in source log")
    # Create-only evidence prevents an offline rescore from erasing earlier failures.
    with args.output.open("x", encoding="utf-8") as target:
        json.dump(result, target, indent=2)
        target.write("\n")

if __name__ == "__main__":
    main()
