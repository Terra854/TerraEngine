"""Offline anchored Water HDR proof for moving and fixed cameras.

Use --bundle ROOT --log stderr.log --output input.json to pin original completed
HDR rows and their bytes, then --input input.json --output score.json. Only the
new anchoredCoverage producer schema is eligible. Synthetic tests prove scorer
behavior, never native acceptance. All paths remain beneath the archive root.
"""
from __future__ import annotations
import argparse
from array import array
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

MAX_PIXELS = 4096 * 4096
MAX_LOG_BYTES = 1024 * 1024 * 1024
PREFIX = "WATER_NATIVE "
KIND = "water-temporal-boundary-pair-completed"
MODE_FIELDS = ("renderer", "backend", "scene", "view", "target", "settingsRevision",
               "waterEpoch", "samples", "aaMode", "upscalingMode", "internalExtent", "outputExtent")
POSE_FIELDS = ("referenceCell", "referenceOffsetMetres", "viewMatrixColumnMajor", "projectionMatrixColumnMajor")

class MissingEvidence(ValueError):
    """Absent proof stays Unverified; it cannot become a zero-valued observation."""

class InvalidEvidence(ValueError):
    """Contradictory ownership, changed bytes, or a measured criterion failure."""

def need(condition, message, invalid=False):
    if not condition:
        raise (InvalidEvidence if invalid else MissingEvidence)(message)

def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)

def wide(value, name, positive=True):
    need(not isinstance(value, bool) and (isinstance(value, int) or isinstance(value, str)), name + " is not an exact identifier", True)
    text = str(value)
    need(text.isascii() and text.isdecimal(), name + " is malformed", True)
    result = int(text)
    need(result <= 2**64 - 1 and (result > 0 or not positive), name + " is out of range", True)
    return result

def finite_vector(value, length, name):
    need(isinstance(value, list) and len(value) == length, name + " is unavailable")
    need(all(type(v) in (int, float) and math.isfinite(v) for v in value), name + " is nonfinite", True)
    return tuple(float(v) for v in value)

def extent(value, name):
    need(isinstance(value, list) and len(value) == 2 and all(type(v) is int and v > 0 for v in value), name + " is unavailable")
    need(value[0] * value[1] <= MAX_PIXELS, name + " exceeds bounded image capacity", True)
    return tuple(value)

def secure(root, relative):
    need(isinstance(relative, str) and relative and not Path(relative).is_absolute(), "Artifact path must be relative", True)
    candidate = (root / relative).resolve()
    need(candidate.is_relative_to(root) and candidate != root, "Artifact escapes archive", True)
    # Resolve alone could hide a link to a replaced in-tree owner.
    part = root
    for component in Path(relative).parts:
        part = part / component
        need(not part.is_symlink(), "Artifact uses a symlink", True)
    return candidate

def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            result.update(chunk)
    return result.hexdigest()

def read_artifact(root, relative, expected_hash, expected_bytes):
    path = secure(root, relative)
    need(path.is_file(), "Missing artifact: " + relative)
    need(path.stat().st_size == expected_bytes, "Artifact byte count changed: " + relative, True)
    data = path.read_bytes()
    need(len(data) == expected_bytes and hashlib.sha256(data).hexdigest() == expected_hash,
         "Artifact digest changed: " + relative, True)
    return data

def map_mask(words, internal, output, jitter):
    """OR the exact positive-weight 2x2 footprint consumed by TemporalResolve."""
    iw, ih = internal
    ow, oh = output
    result = bytearray(ow * oh)
    for y in range(oh):
        gy = min(1.0, max(0.0, (y + .5) / oh + jitter[1])) * ih - .5
        by = math.floor(gy)
        fy = gy - by
        for x in range(ow):
            gx = min(1.0, max(0.0, (x + .5) / ow + jitter[0])) * iw - .5
            bx = math.floor(gx)
            fx = gx - bx
            covered = False
            for dy in range(2):
                for dx in range(2):
                    weight = (fx if dx else 1 - fx) * (fy if dy else 1 - fy)
                    if weight > 0 and words[min(ih - 1, max(0, by + dy)) * iw + min(iw - 1, max(0, bx + dx))]:
                        covered = True
            result[y * ow + x] = covered
    return result

def erode(mask, size, radius=2):
    """Use the declared two-pixel interior, including image and hole boundaries."""
    width, height = size
    need(radius == 2, "The acceptance erosion is fixed at two output pixels", True)
    result = []
    for y in range(radius, height - radius):
        for x in range(radius, width - radius):
            if all(mask[(y + dy) * width + x + dx]
                   for dy in range(-radius, radius + 1) for dx in range(-radius, radius + 1)):
                result.append(y * width + x)
    return result

def luminance(data, vk_format, indices):
    need(vk_format in (97, 109), "HDR format must be actual linear RGBA16F or RGBA32F", True)
    decoder = struct.Struct("<4e" if vk_format == 97 else "<4f")
    result = []
    for index in indices:
        rgba = decoder.unpack_from(data, index * decoder.size)
        need(all(math.isfinite(v) for v in rgba), "Nonfinite HDR pixel", True)
        result.append(.2126 * rgba[0] + .7152 * rgba[1] + .0722 * rgba[2])
    return result

def relative_error(values, reference):
    need(bool(values) and len(values) == len(reference), "No positive eroded measurement domain")
    need(all(v > 0 for v in reference), "Settled luminance must be strictly positive")
    return max(abs(a - b) / b for a, b in zip(values, reference))


def logged_rows(data):
    for number, raw in enumerate(data.splitlines(), 1):
        if not raw.startswith(PREFIX.encode()):
            continue
        try:
            row = json.loads(raw[len(PREFIX):])
        except (ValueError, UnicodeError):
            continue
        if row.get("kind") == KIND and "anchoredCoverage" in row:
            yield number, raw, row


def read_validation_log(root, relative):
    # Native receipts use stderr, but the engine logger may report a Vulkan
    # synchronization hazard on stdout with no VUID in the message.
    log = secure(root, relative)
    need(log.is_file(), "Native host log is missing: " + relative)
    need(log.stat().st_size <= MAX_LOG_BYTES, "Native log exceeds bounded capacity", True)
    data = log.read_bytes()
    markers = (b"VUID-", b"Validation Error", b"SYNC-HAZARD-")
    error = next((token for token in markers if token in data), None)
    if not error and b"[Vulkan]" in data:
        error = any(b"[ERROR]" in line and b"[Vulkan]" in line for line in data.splitlines())
    need(not error, "Native validation errors forbid optical acceptance: " + relative, True)
    return data


def bundle_archive(root, log_relative):
    """Pin existing completed receipts and bytes. This does not qualify a frame."""
    root = Path(root).resolve()
    stdout_relative = Path(log_relative).with_name("stdout.log").as_posix()
    need(stdout_relative != Path(log_relative).as_posix(), "Receipt log must differ from stdout", True)
    stdout_hash = hashlib.sha256(read_validation_log(root, stdout_relative)).hexdigest()
    data = read_validation_log(root, log_relative)
    records = []
    for number, raw, row in logged_rows(data):
        entry = {"lineNumber": number, "lineSha256": hashlib.sha256(raw).hexdigest()}
        for role in ("normal", "currentOnly"):
            path = secure(root, row[role + "Path"])
            need(path.is_file(), "Missing completed HDR artifact")
            entry[role + "Sha256"] = digest(path)
        records.append(entry)
    need(len(records) <= 512, "Too many anchored HDR records", True)
    return {"schemaVersion": 1, "fixtureId": "water-moving-anchor-optical-input-v1",
            "archiveRoot": str(root), "sourceLog": {"path": log_relative,
            "sha256": hashlib.sha256(data).hexdigest()}, "stdoutSha256": stdout_hash, "records": records}


def decode_mask(root, item, size, samples, expected_classes=None, *, spill=False):
    need(isinstance(item, dict), "Native mask owner is missing")
    need(item.get("format") == "R32_UINT_LE" and (item.get("width"), item.get("height")) == size,
         "Native mask format/extent disagrees with current raster", True)
    expected = size[0] * size[1] * 4
    need(item.get("bytes") == expected, "Native mask byte count differs", True)
    data = read_artifact(root, item["path"], item["sha256"], expected)
    words = array("I")
    words.frombytes(data)
    if sys.byteorder != "little":
        words.byteswap()
    need(words.itemsize == 4, "UInt32 decoder is unavailable", True)
    lanes = (1 << samples) - 1
    # Private rerasterization writes current lanes, including for frozen geometry.
    # A nonzero word adds New and BlockHistory. With
    # MSAA, current coverage differs from the zero previous lanes, so it is
    # also Mixed. Check the full word before reducing it to physical lanes.
    flags = 0x90000000 | (0x20000000 if samples == 4 else 0)
    for i, word in enumerate(words):
        if not word:
            continue
        sample_lanes = word & lanes
        classes = word & (0x300 if spill else 0x1C00)
        need(not spill or classes in (0x100, 0x300), "Spill mask lost its native surface class", True)
        need(sample_lanes and classes and word == (sample_lanes | classes | flags),
             "Unexpected sample/class bits in normalized diagnostic mask", True)
        need(expected_classes is None or classes == expected_classes,
             "Diagnostic anchor class differs from the retained event", True)
        words[i] = sample_lanes
    return words


def anchor_classes(key):
    # Mirror the native raster classes. Spill geometry always includes Surface
    # and the same shader may also tag Foam from the retained optical field.
    if key.get("domain") == "Crest":
        need(key.get("band") == "Swell" and type(key.get("componentIndex")) is int and key["componentIndex"] == 0,
             "Invalid retained crest component", True)
        ordinal = key.get("ordinal")
        try:
            valid_ordinal = isinstance(ordinal, str) and str(int(ordinal)) == ordinal and -(2**63) <= int(ordinal) < 2**63
        except ValueError:
            valid_ordinal = False
        need(valid_ordinal, "Invalid conserved crest ordinal", True)
        lower, upper = finite_vector(key.get("alongshoreIntervalMetres"), 2, "crest interval")
        along, = finite_vector([key.get("alongshoreMetres")], 1, "crest section")
        need(lower < upper and lower <= along <= upper, "Declared crest section is outside its interval", True)
        actors = key.get("sourceActorIds")
        need(isinstance(actors, list) and 0 < len(actors) <= 256, "Missing retained native spill actors")
        ids = {wide(actor, "spill actor", positive=False) for actor in actors}
        need(len(ids) == len(actors) and wide(key.get("sourceTriangleCount"), "sourceTriangleCount") >= len(ids),
             "Retained crest triangle and actor counts disagree", True)
        for field in ("bodyComponentGeneration", "bodyTransformRevision", "waterEpoch"):
            wide(key.get(field), field)
        body = key.get("body")
        need(isinstance(body, dict), "No exact crest body owner")
        body_id = body.get("objectId")
        need(isinstance(body_id, str) and len(body_id) == 32 and all(c in "0123456789abcdef" for c in body_id),
             "Malformed crest body identity", True)
        for field in ("sceneGeneration", "objectGeneration", "authoredRevision"):
            wide(body.get(field), field)
        return None
    if key.get("domain") == "Contact":
        kind = key.get("kind")
        need(type(kind) is int and kind in range(4), "Unknown retained contact kind", True)
        return 0x400 if kind == 0 else 0x800
    need(key.get("domain") == "Stream" and type(key.get("impact")) is bool,
         "Unknown retained stream event", True)
    return 0x1800 if key["impact"] else 0x1000


def validate_row(root, row, pin):
    need(row.get("kind") == KIND and row.get("schemaVersion") == 1
         and row.get("proofScope") == "SameCommandTemporalBoundaryHDR", "No actual completed same-command HDR owner")
    for key in ("frame", "temporalRecording", "coveringFenceEpoch", "submissionSerial", "waterTarget", "waterEpoch"):
        wide(row[key], key)
    wide(row["normalPreviousFrame"], "normalPreviousFrame", positive=False)
    wide(row["frameSlot"], "frameSlot", positive=False)
    coverage = row.get("anchoredCoverage")
    need(isinstance(coverage, dict), "Carried native anchor coverage is unavailable")
    need(coverage.get("phase") in ("Recovery", "Settled"), "Unknown anchor phase", True)
    wide(coverage["anchorSourceFrame"], "anchorSourceFrame")
    wide(coverage["anchorSourceRecordingId"], "anchorSourceRecordingId")
    need(isinstance(coverage.get("anchorKey"), dict) and bool(coverage["anchorKey"]), "Full conserved event key is unavailable")
    expected_classes = anchor_classes(coverage["anchorKey"])
    spill = coverage["anchorKey"].get("domain") == "Crest"
    need(coverage.get("currentUnionComplete") is True, "Current competitor enumeration is incomplete")
    count = wide(coverage["currentSegments"], "currentSegments", positive=False)
    triangles = wide(coverage.get("currentSpillTriangles", 0), "currentSpillTriangles", positive=False)
    if spill:
        need(count == 0 and "currentSpillTriangles" in coverage, "Crest replay has unaccounted current geometry", True)
        need(wide(coverage["anchorKey"]["waterEpoch"], "crest waterEpoch") == wide(row["waterEpoch"], "waterEpoch"),
             "Conserved crest changed Water epoch", True)
        if "anchorSourceWaterTick" in coverage:
            need(wide(coverage["anchorSourceWaterTick"], "anchorSourceWaterTick", positive=False)
                 <= wide(row["waterTick"], "waterTick", positive=False), "Crest source tick is newer than its capture", True)
        count = triangles
    else:
        need(triangles == 0, "Capsule replay has unexpected spill metadata", True)
    pose = coverage.get("pose")
    need(isinstance(pose, dict) and all(key in pose for key in MODE_FIELDS + POSE_FIELDS), "Exact native mode/pose proof is incomplete")
    internal, output = extent(pose["internalExtent"], "internalExtent"), extent(pose["outputExtent"], "outputExtent")
    need((row.get("width"), row.get("height")) == output, "HDR extent differs from actual output", True)
    need(pose["samples"] in (1, 4) and type(pose["samples"]) is int, "Unsupported physical sample count", True)
    need(type(pose["aaMode"]) is int and pose["aaMode"] in range(6)
         and type(pose["upscalingMode"]) is int and pose["upscalingMode"] in (0, 1), "Invalid actual mode", True)
    need(pose["upscalingMode"] == 1 or pose["aaMode"] == 5, "No temporal normal path exists for recovery")
    need(pose["samples"] == (4 if pose["aaMode"] == 4 else 1), "Actual AA/sample tuple is inconsistent", True)
    for key in ("renderer", "backend", "scene", "view", "target", "settingsRevision", "waterEpoch"):
        wide(pose[key], key)
    need(wide(pose["waterEpoch"], "waterEpoch") == wide(row["waterEpoch"], "waterEpoch"), "HDR/anchor Water epoch differs", True)
    finite_vector(pose["referenceOffsetMetres"], 3, "referenceOffsetMetres")
    finite_vector(pose["viewMatrixColumnMajor"], 16, "viewMatrix")
    finite_vector(pose["projectionMatrixColumnMajor"], 16, "projectionMatrix")
    need(isinstance(pose["referenceCell"], list) and len(pose["referenceCell"]) == 3
         and all(type(v) in (str, int) and str(v).lstrip("-").isascii()
                 and str(v).lstrip("-").isdecimal() and -(2**63) <= int(v) < 2**63
                 for v in pose["referenceCell"]), "Canonical cell identity is unavailable", True)
    jitter = finite_vector(row.get("currentJitterUV"), 2, "currentJitterUV")
    finite_vector(row.get("previousJitterUV"), 2, "previousJitterUV")
    need(finite_vector(pose.get("currentJitterUV"), 2, "pose.currentJitterUV") == jitter
         and wide(pose["jitterPhase"], "pose.jitterPhase", positive=False) == wide(row["jitterPhase"], "jitterPhase", positive=False),
         "Anchor raster pose and HDR jitter disagree", True)
    wide(row["jitterPhase"], "jitterPhase", positive=False)
    need(all(abs(jitter[i]) <= 2 / internal[i] for i in range(2)), "Raster jitter is outside a bounded sample", True)
    stride = 8 if row.get("format") == 97 else 16 if row.get("format") == 109 else 0
    need(stride, "Actual linear floating HDR format is unavailable")
    images = {}
    for role in ("normal", "currentOnly"):
        size = output[0] * output[1] * stride
        need(row.get(role + "Bytes") == size, "Completed HDR byte count disagrees with extent", True)
        images[role] = read_artifact(root, row[role + "Path"], pin[role + "Sha256"], size)
    competitor = coverage.get("currentMask")
    if competitor is None:
        need(count == 0, "Missing union mask for real current competitors")
        current = bytearray(output[0] * output[1])
    else:
        current = map_mask(decode_mask(root, competitor, internal, pose["samples"], spill=spill), internal, output, jitter)
        need(count > 0 or not any(current), "Zero current count contradicts positive competitor mask", True)
    anchor = coverage.get("anchorMask")
    if coverage["phase"] == "Recovery":
        need(type(coverage.get("ordinal")) is int and coverage["ordinal"] in (0, 1, 2), "Recovery ordinal is invalid", True)
        anchor_mask = map_mask(decode_mask(root, anchor, internal, pose["samples"], expected_classes, spill=spill), internal, output, jitter)
        need(any(anchor_mask), "Historical anchor has no actual surviving pixels")
        roi = erode(bytearray(a and not c for a, c in zip(anchor_mask, current)), output)
        need(bool(roi), "No positive two-pixel-eroded revealed anchor region")
    else:
        need(anchor is None and (spill or (count == 0 and not any(current))),
             "Settled reference still contains native transient geometry")
        roi = []
    return {"receipt": row, "coverage": coverage, "pose": pose, "internal": internal,
            "output": output, "jitter": jitter, "images": images, "roi": roi,
            "settled_spill": current if spill and coverage["phase"] == "Settled" and count else None}


def inverse_camera(pose):
    """Recover camera position/orientation from the actual affine view matrix."""
    values = pose["viewMatrixColumnMajor"]
    rows = [[float(values[c * 4 + r]) for c in range(4)] + [float(r == c) for c in range(4)] for r in range(4)]
    for c in range(4):
        pivot = max(range(c, 4), key=lambda r: abs(rows[r][c]))
        need(abs(rows[pivot][c]) > 1e-15, "Native view matrix is singular", True)
        rows[c], rows[pivot] = rows[pivot], rows[c]
        factor = rows[c][c]
        rows[c] = [v / factor for v in rows[c]]
        for r in range(4):
            if r != c:
                factor = rows[r][c]
                rows[r] = [a - factor * b for a, b in zip(rows[r], rows[c])]
    inverse = [row[4:] for row in rows]
    need(abs(inverse[3][3]) > 1e-15, "Native camera has no finite origin", True)
    eye = tuple(inverse[r][3] / inverse[3][3] for r in range(3))
    axes = tuple(inverse[r][c] for r in range(3) for c in range(3))
    return eye, axes


def genuinely_moved(a, b):
    # Projection jitter alone is not camera motion; canonical cell rebasing
    # alone is not either. Reject differences within float32 reconstruction
    # uncertainty rather than presenting them as a deliberate camera movement.
    ae, aa = inverse_camera(a)
    be, ba = inverse_camera(b)
    displacement = [math.fsum(((int(b["referenceCell"][i]) - int(a["referenceCell"][i])) * 65536,
                              b["referenceOffsetMetres"][i] - a["referenceOffsetMetres"][i], be[i], -ae[i])) for i in range(3)]
    bound = 16 * 2**-23 * max(1.0, *(abs(v) for v in ae + be))
    return max(abs(v) for v in displacement) > bound or max(abs(x - y) for x, y in zip(aa, ba)) > 16 * 2**-23


def mode_key(frame):
    return canonical([{key: frame["pose"][key] for key in MODE_FIELDS},
                      wide(frame["receipt"]["waterTarget"], "waterTarget")])


def pose_key(frame):
    return canonical({key: frame["pose"][key] for key in POSE_FIELDS})


def anchor_key(frame):
    c = frame["coverage"]
    return canonical([c["anchorSourceFrame"], c["anchorSourceRecordingId"], c["anchorKey"], c.get("anchorSourceWaterTick")])


def score_group(frames, camera_route="Moving"):
    recovery = sorted((f for f in frames if f["coverage"]["phase"] == "Recovery"), key=lambda f: f["coverage"]["ordinal"])
    settled = [f for f in frames if f["coverage"]["phase"] == "Settled"]
    need(len(recovery) == 3 and [f["coverage"]["ordinal"] for f in recovery] == [0, 1, 2], "Exactly three unambiguous accepted recovery views are required")
    first = recovery[0]
    key, mode = anchor_key(first), mode_key(first)
    source_frame = wide(first["coverage"]["anchorSourceFrame"], "anchorSourceFrame")
    source_recording = wide(first["coverage"]["anchorSourceRecordingId"], "anchorSourceRecordingId")
    previous = source_frame
    records = set()
    for frame in recovery:
        row = frame["receipt"]
        need(anchor_key(frame) == key and mode_key(frame) == mode, "Recovery changed conserved event or native owner/mode", True)
        need(wide(row["normalPreviousFrame"], "normalPreviousFrame") == previous, "Recovery skipped or replaced an accepted predecessor", True)
        need(wide(row["frame"], "frame") > previous, "Accepted frame order is invalid", True)
        recording = wide(row["temporalRecording"], "temporalRecording")
        need(recording not in records and recording != source_recording, "Native temporal recording was repeated", True)
        records.add(recording)
        previous = wide(row["frame"], "frame")
    if camera_route == "Moving":
        need(any(genuinely_moved(first["pose"], f["pose"]) for f in recovery[1:]), "No distinct accepted camera motion")
    else:
        need(all(pose_key(f) == pose_key(first) for f in recovery), "Fixed recovery changed the native pose", True)
    measures = []
    used_settled_frames = set()
    for index, frame in enumerate(recovery):
        row, roi = frame["receipt"], frame["roi"]
        matches = [f for f in settled if anchor_key(f) == key and mode_key(f) == mode
                   and pose_key(f) == pose_key(frame) and f["jitter"] == frame["jitter"]
                   and f["receipt"]["jitterPhase"] == row["jitterPhase"]
                   and f["receipt"]["format"] == row["format"]
                   and wide(f["receipt"]["frame"], "frame") > previous
                   and wide(f["receipt"]["waterTick"], "waterTick", positive=False) > wide(row["waterTick"], "waterTick", positive=False)]
        # Three identical-phase late observations establish local rest at each
        # camera pose. Comparing pixels across different cameras cannot do that.
        need(len(matches) >= 3, "Three distinct settled exact-pose/jitter HDR observations are missing")
        matches.sort(key=lambda f: wide(f["receipt"]["frame"], "frame"))
        selected = matches[:3]
        need(all(f.get("settled_spill") is None or not any(f["settled_spill"][i] for i in roi) for f in selected),
             "A settled reference has another native transient on the revealed footprint")
        ids = [wide(f["receipt"]["frame"], "frame") for f in selected]
        need(len(set(ids)) == 3 and not used_settled_frames.intersection(ids), "Settled native images were reused", True)
        used_settled_frames.update(ids)
        values = [luminance(f["images"]["normal"], f["receipt"]["format"], roi) for f in selected]
        need(values[0] == values[1] == values[2], "Settled local HDR luminance is not stationary")
        baseline = values[0]
        normal = luminance(frame["images"]["normal"], row["format"], roi)
        current = luminance(frame["images"]["currentOnly"], row["format"], roi)
        reference_error = relative_error(current, baseline)
        need(reference_error <= .1, "Current-only reference differs from the independent settled scene")
        error = relative_error(normal, baseline)
        measures.append({"acceptedViewOffset": index + 1, "frame": row["frame"],
                         "normalPreviousFrame": row["normalPreviousFrame"], "positiveErodedPixels": len(roi),
                         "maximumRelativeLuminanceError": error, "currentOnlyRelativeError": reference_error,
                         "settledFrames": ids, "criterionSatisfied": error <= .1})
    # When the first recovery frame is already clean, preserve the measured
    # pixels. An independent live-effect contrast witness is still needed
    # before treating identical recovery pairs as optical acceptance.
    contrast = any(luminance(f["images"]["normal"], f["receipt"]["format"], f["roi"])
                   != luminance(f["images"]["currentOnly"], f["receipt"]["format"], f["roi"]) for f in recovery)
    recovered = next((i + 1 for i in range(3) if all(m["criterionSatisfied"] for m in measures[i:])), None)
    grade = "Failed" if not recovered else f"Observed{camera_route}CameraAnchoredHDRRecoverySubset" if contrast else "Unverified"
    result = {"grade": grade, "anchorKey": first["coverage"]["anchorKey"], "anchorSourceFrame": source_frame,
              "anchorSourceRecordingId": source_recording, "withinToleranceFromAcceptedView": recovered,
              "recoveredAtAcceptedView": recovered if contrast else None, "recoveryPairContrastObserved": contrast,
              "threshold": .1, "erosionOutputPixels": 2, "frames": measures, "cameraRoute": camera_route,
              "scope": "Actual carried native anchor and complete current competitor union; linear HDR only"}
    if recovered and not contrast:
        result["reason"] = "The revealed pixels match within tolerance, but an independent live-effect contrast witness is missing"
    return result


def score_manifest(manifest, camera_route="Moving"):
    report = {"schemaVersion": 1, "fixtureId": "water-moving-anchor-optical-score-v1", "grade": "Unverified",
              "sequences": [], "missing": [], "scope": f"{camera_route}-camera anchored HDR subset; no displayed or source-removal proof"}
    try:
        need(manifest.get("schemaVersion") == 1 and manifest.get("fixtureId") == "water-moving-anchor-optical-input-v1", "Unknown input bundle", True)
        root = Path(manifest["archiveRoot"]).resolve()
        source = manifest["sourceLog"]
        source_relative = Path(source["path"])
        stdout_relative = source_relative.with_name("stdout.log").as_posix()
        need(stdout_relative != source_relative.as_posix(), "Receipt log must differ from stdout", True)
        actual_stdout_hash = hashlib.sha256(read_validation_log(root, stdout_relative)).hexdigest()
        need(actual_stdout_hash == manifest.get("stdoutSha256"), "Native stdout log changed or was not pinned", True)
        data = read_validation_log(root, source["path"])
        need(hashlib.sha256(data).hexdigest() == source["sha256"], "Native source log changed", True)
        rows = {line: (raw, row) for line, raw, row in logged_rows(data)}
        pins = manifest.get("records")
        need(isinstance(pins, list) and 0 < len(pins) <= 512, "No bounded native anchored receipt set")
        need(len({p["lineNumber"] for p in pins}) == len(pins), "Native receipt is duplicated", True)
        frames = []
        used_artifacts = set()
        used_completions = set()
        for pin in pins:
            need(pin["lineNumber"] in rows, "Pinned native receipt is missing", True)
            raw, row = rows[pin["lineNumber"]]
            need(hashlib.sha256(raw).hexdigest() == pin["lineSha256"], "Pinned native receipt changed", True)
            completion = (wide(row["frameSlot"], "frameSlot", positive=False),
                          wide(row["coveringFenceEpoch"], "coveringFenceEpoch"),
                          wide(row["submissionSerial"], "submissionSerial"))
            need(completion not in used_completions, "One native completion was reused as another observation", True)
            used_completions.add(completion)
            artifacts = [row["normalPath"], row["currentOnlyPath"]]
            for name in ("anchorMask", "currentMask"):
                item = row["anchoredCoverage"].get(name)
                if item is not None:
                    artifacts.append(item["path"])
            for relative in artifacts:
                resolved = secure(root, relative)
                need(resolved not in used_artifacts, "Native image/mask artifact was reused across observation roles or frames", True)
                used_artifacts.add(resolved)
            frames.append(validate_row(root, row, pin))
        groups = {}
        for frame in frames:
            groups.setdefault(anchor_key(frame), []).append(frame)
        for group in groups.values():
            try:
                report["sequences"].append(score_group(group, camera_route))
            except (MissingEvidence, InvalidEvidence) as error:
                report["sequences"].append({"grade": "Failed" if isinstance(error, InvalidEvidence) else "Unverified", "reason": str(error)})
        grades = [s["grade"] for s in report["sequences"]]
        observed = f"Observed{camera_route}CameraAnchoredHDRRecoverySubset"
        report["grade"] = "Failed" if "Failed" in grades else observed if grades and all(g == observed for g in grades) else "Unverified"
    except (MissingEvidence, InvalidEvidence, KeyError, ValueError, OSError, TypeError, OverflowError) as error:
        report["grade"] = "Failed" if isinstance(error, InvalidEvidence) else "Unverified"
        report["missing"].append(str(error))
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--input", type=Path)
    inputs.add_argument("--bundle", type=Path, metavar="ARCHIVE_ROOT")
    parser.add_argument("--log", default="stderr.log")
    parser.add_argument("--camera-route", choices=("Moving", "Fixed"), default="Moving")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    need(not args.output.exists(), "Output must be fresh", True)
    if args.bundle:
        result = bundle_archive(args.bundle, args.log)
    else:
        result = score_manifest(json.loads(args.input.read_text(encoding="utf-8-sig")), args.camera_route)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    if args.input:
        print(result["grade"])
        return 0 if result["grade"] == f"Observed{args.camera_route}CameraAnchoredHDRRecoverySubset" else 1 if result["grade"] == "Failed" else 2
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
