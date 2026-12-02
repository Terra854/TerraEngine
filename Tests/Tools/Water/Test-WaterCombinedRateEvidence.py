"""Join the completed Water rate receipts to the normal camera readback."""
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

root = Path(sys.argv[1]).resolve()
expected_device = sys.argv[2]
lanes = ('EditorGameView', 'ExportedRuntime')
matching_frame = ('frame', 'renderer', 'backend', 'publicationIndex', 'settingsRevision')

def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))

def equal(a, b, keys):
    return all(key in a and key in b and a[key] == b[key] for key in keys)

def sole(rows):
    return rows[0] if len(rows) == 1 else None

def verify_motion(inbox, rows, color, view, fine, completed):
    """Use the independently projected Water interior and the native motion texture."""
    candidate = sole([row for row in rows if equal(row, color, matching_frame)
                      and equal(row, color, ('readbackSerial', 'frameSlot'))])
    result = {'grade': 'Unverified'}
    if not candidate or not candidate['sampleZero'] or not completed.get('previousWaterFrame', 0):
        return result
    if candidate['rasterTarget'] != view['rasterTarget']:
        return result
    width, height = candidate['width'], candidate['height']
    if [width, height] != fine['rasterExtent']:
        return result
    artifact = inbox / 'Frames' / candidate['path']
    if not artifact.is_file() or artifact.stat().st_size != width * height * 16:
        return result
    motion = artifact.read_bytes()
    eligible = valid = 0
    max_pixel_motion = 0.0
    for word_index, bits in enumerate(fine['maskWords']):
        for bit in range(32):
            index = word_index * 32 + bit
            if index >= width * height or not bits & (1 << bit):
                continue
            eligible += 1
            x, y, _, validity = struct.unpack_from('<4f', motion, index * 16)
            if not all(math.isfinite(value) for value in (x, y, validity)) or validity < 0.99:
                continue
            valid += 1
            max_pixel_motion = max(max_pixel_motion, math.hypot(x, y))
    result.update({
        'previousWaterFrame': completed['previousWaterFrame'],
        'eligibleWaterPixels': eligible, 'validMotionPixels': valid,
        'maximumMotionVectorLength': max_pixel_motion,
        'source': str(artifact), 'sha256': hashlib.sha256(motion).hexdigest(),
    })
    if eligible and valid == eligible:
        result['grade'] = 'ObservedValidSampleZeroWaterMotion'
    return result

def verify_lane(lane):
    inbox = root / lane
    output = {'host': lane, 'grade': 'Unverified', 'observations': []}
    if not (inbox/'stderr.log').is_file() or not (inbox/'water-combined-observation.json').is_file():
        return output
    managed = load(inbox/'water-combined-observation.json')
    request = sole([r for r in managed.get('attempts',[]) if r['caseId'] == 'temporal-msaa4-rate-on'])
    if request is None or request['receipt']['state'] != 'Applied':
        return output
    receipt = request['receipt']
    scope = inbox/'water-fine-scope.json'
    if not scope.is_file():
        return output
    digest = hashlib.sha256(scope.read_bytes()).hexdigest()
    rows = [json.loads(line[13:]) for line in (inbox/'stderr.log').read_text(errors='replace').splitlines()
            if line.startswith('WATER_NATIVE {') and line.endswith('}')]
    groups = {}
    for row in rows:
        groups.setdefault(row['kind'], []).append(row)
    output['completedOpaqueObservations'] = len(groups.get('water-opaque-coarse-completed', []))
    output['completedWaterObservations'] = len(groups.get('water-fine-rate-completed', []))
    errors = sum((inbox/name).read_text(errors='replace').count('VUID-') for name in ('stdout.log','stderr.log'))
    output['validationErrors'] = errors
    if errors:
        return output
    mode = 2 if lane == 'ExportedRuntime' else 0
    for coarse in groups.get('water-opaque-coarse-completed', []):
        if coarse['status'] != 'PositiveOpaqueCoarse' or not coarse['normalReadbackMatched']:
            continue
        if coarse['settingsRevision'] != int(receipt['effectiveRevision']) or coarse['frame'] < int(receipt['appliedFrameId']):
            continue
        fine = sole([r for r in groups.get('water-fine-rate-completed', []) if equal(r, coarse, matching_frame)])
        view = sole([r for r in groups.get('view-admitted', []) if equal(r, coarse, matching_frame) and r['outputKind'] == mode])
        image = sole([r for r in groups.get('water-output-completed', []) if equal(r, coarse, matching_frame)])
        if not fine or not view or not image:
            continue
        if not (view['samples'] == 4 and view['upscalingMode'] == 1 and view['sampleZeroMotion']
                and view['waterMotionRecorded'] and view['temporalResolveCount'] == 1 and view['opaqueRateAttachment']
                and view['waterTarget'] == fine['waterTarget'] and view['rasterTarget'] == coarse['rasterTarget']
                and equal(view, fine, ('sourceTarget','waterEpoch','waterTick','waterRevision','view'))):
            continue
        if not (fine['positiveFine'] and fine['actualFenceComplete'] and fine['eligibleInvocations'] > 0
                and fine['coarseInvocations'] == fine['invalidRateInvocations'] == 0
                and fine['deviceUuid'] == image['deviceUuid'] == expected_device):
            continue
        valid_scope = {'runNonce': managed['runNonce'], 'bootId': managed['bootId'],
                       'hostType': lane, 'caseId': request['caseId'], 'hostManifestSha256': digest}
        if not equal(fine, valid_scope, valid_scope.keys()):
            continue
        coarse_path = inbox/'Frames'/coarse['artifact']
        pixels = inbox/'Frames'/image['path']
        if not coarse_path.is_file() or not pixels.is_file() or pixels.stat().st_size != image['width']*image['height']*4:
            continue
        hist = load(coarse_path)
        if (not equal(hist['independentInputs'], valid_scope, valid_scope.keys())
                or hist['deviceUuid'] != expected_device or not hist['actualGpuSourceOwnerMatched']
                or hist['rateImageGeneration'] != fine['opaqueRateGeneration']
                or hist['rateInputFrame'] != fine['inputColorFrame']
                or hist['viewLifetime'] != fine['nativeViewLifetime']):
            continue
        covered = sole([r for r in groups.get('water-completed', []) if equal(r, fine,
            ('frame','renderer','backend','view','sourceTarget','waterTarget','waterRevision','waterEpoch','waterTick','useEpoch'))
            and r['frameSlot'] == image['frameSlot']])
        if not covered:
            continue
        if mode == 2 and not sole([r for r in groups.get('runtime-present', []) if r['result'] == 0
                 and equal(r, image, ('frame','renderer','backend','presentationTarget','frameSlot'))]):
            continue
        output['observations'].append({
            'frame': view['frame'], 'settingsRevision': view['settingsRevision'],
            'samples': view['samples'], 'rasterExtent': [view['internalWidth'],view['internalHeight']],
            'outputExtent': [image['width'],image['height']],
            'coarseEligible': hist['eligibleFragments'], 'coarseFragments': hist['coarseFragments'],
            'waterFineFragments': fine['eligibleInvocations'], 'waterCoarseFragments': fine['coarseInvocations'],
            'colorReadback': str(pixels), 'colorSha256': hashlib.sha256(pixels.read_bytes()).hexdigest(),
            'opaqueHistogram': str(coarse_path), 'waterUseEpoch': covered['useEpoch'],
            'motion': verify_motion(inbox, groups.get('water-motion-completed', []), image, view, fine, covered)})
    if output['observations']:
        output['grade'] = 'ObservedCoarseOpaqueAndFineWater'
    return output

data = {'schemaVersion': 1, 'fixture': 'water-combined-rate-evidence-v1', 'lanes': [verify_lane(lane) for lane in lanes]}
(root/'combined-rate-proof.json').write_text(json.dumps(data, indent=2)+'\n')
for lane in data['lanes']:
    print(lane['host'],lane['grade'],len(lane['observations']))
