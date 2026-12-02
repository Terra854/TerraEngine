"""Pure Coast grading regressions. Generated rows are algorithm-only controls.
Run: python Tests/Tools/Water/TestWaterCoastMeasurements.py
"""
import copy,hashlib,importlib.util,json,math,pathlib,struct,tempfile,unittest
spec=importlib.util.spec_from_file_location('coast',pathlib.Path(__file__).with_name('WaterCoastMeasurements.py'));coast=importlib.util.module_from_spec(spec);spec.loader.exec_module(coast)
def topology():
	return {'gridVertices':[{'x2':0,'z2':0},{'x2':2,'z2':0},{'x2':2,'z2':2},{'x2':0,'z2':2}],'gridTriangles':[[0,1,2],[0,2,3]],'rootExtentUnits':1,'triangles':[[0,1,2],[0,2,3]],'draws':[{'firstTriangle':0,'triangleCount':2}],'coveredRadiusMetres':100,'requiredRadiusMetres':None,'camera':None}
def inputs():
	plan={'sourceBand':'Swell','sourceRow':0,'deepCrossShoreMetres':100,'shallowCrossShoreMetres':192,'maximumBracketSeconds':.25,'requiredTransformingCount':4,'crests':[{'ordinal':str(-i),'alongshoreMetres':72+i*4} for i in range(5)]};frames=[]
	for i,key in enumerate(plan['crests']):
		for shallow,section in ((False,100),(True,192)):
			for after in (False,True):
				t=(10 if shallow else 1)+i*.5+(.1 if after else 0);frame=int(round(t*100));stamp={'sceneGeneration':'1','epoch':'7','tick':str(round(t*60)),'secondsBits':str(struct.unpack('<Q',struct.pack('<d',t))[0])};token={k:'1' for k in ('rendererGeneration','backendGeneration','viewId','targetGeneration')};token['frameId']=str(frame)
				anchor={'status':'CpuPhaseObserved','key':{'band':'Swell','componentIndex':0,**key,'sectionCrossShoreMetres':section},'phasePosition':{'cell':['0','0','0'],'offsetMetres':[section+(1 if after else -1)*(.1 if shallow else .2),0,key['alongshoreMetres']]},'phaseGradient':[2 if shallow else 1,.5],'componentSteepness':.7 if shallow else .3,'sectionPhaseResidualRadians':-.1 if after else .1}
				m={'nativeToken':token,'waterStamp':stamp,'body':{'objectId':'algorithm-only'},'phaseAnchors':[anchor],'waveField':{'bodyIdentity':{'objectId':'algorithm-only'}}};frames.append(({},m))
	return frames,plan
class CoastTests(unittest.TestCase):
	def test_additive_breaking_section_keeps_original_source_and_all_tracks(self):
		root=pathlib.Path(__file__).resolve().parents[3]/"Tests/Fixtures/Water/CoastMeasurements"
		original=json.loads((root/"fixed-sections.json").read_bytes());breaking=json.loads((root/"fixed-breaking-sections.json").read_bytes())
		for key in ("sourceScenario","sourceSceneSha256","sourceDepthSha256","sourceBand","sourceRow","crests","deepCrossShoreMetres","maximumBracketSeconds","breakingBand"):
			self.assertEqual(original[key],breaking[key])
		self.assertEqual(original["shallowCrossShoreMetres"],192);self.assertEqual(breaking["shallowCrossShoreMetres"],196)
		request=coast.coast_measurement_request(breaking,"shore");self.assertEqual(len(request["crestKeys"]),10)
		self.assertEqual({x["sectionCrossShoreMetres"] for x in request["crestKeys"]},{100,196})
		self.assertEqual(len(breaking["nativePoints"]),15);self.assertEqual({x[0] for x in breaking["nativePoints"]},{-6,-4,-2})

	def test_complete_mesh_is_not_horizon(self):
		r=coast.grade_stitch(topology());self.assertEqual(r['grade'],'ObservedCompletedNativeStitchTopology');self.assertEqual(r['horizon'],'Unverified')
	def test_short_native_draw(self):
		t=topology();t['draws'][0]['triangleCount']=1;self.assertEqual(coast.grade_stitch(t)['grade'],'Unverified')
	def test_duplicate_native_draw(self):
		t=topology();t['draws']*=2;self.assertEqual(coast.grade_stitch(t)['grade'],'Unverified')
	def test_mesh_crack(self):
		t=topology();t['gridVertices'].append({'x2':1,'z2':1});t['gridTriangles'][1]=[0,4,3];self.assertEqual(coast.grade_stitch(t)['grade'],'Unverified')
	def test_duplicate_mesh_triangle(self):
		t=topology();t['gridTriangles'][1]=t['gridTriangles'][0];self.assertEqual(coast.grade_stitch(t)['grade'],'Unverified')
	def test_all_predeclared_phase_brackets(self):
		f,p=inputs();r=coast.grade_phase(f,p);self.assertEqual(r['grade'],'ObservedAcceptedCpuPhaseTransformation');self.assertEqual(r['transformingCount'],5);self.assertEqual(r['visibleSpill'],'Unverified');self.assertEqual(r['groupDispersion'],'Unverified')
	def test_missing_track_never_disappears_from_denominator(self):
		f,p=inputs();f=f[:-1];self.assertEqual(coast.grade_phase(f,p)['grade'],'Unverified')
	def test_unrelated_native_lifetime(self):
		f,p=inputs();f[1][1]['nativeToken']['targetGeneration']='99';self.assertEqual(coast.grade_phase(f,p)['grade'],'Unverified')
	def test_too_sparse_clock(self):
		f,p=inputs();p['maximumBracketSeconds']=.01;self.assertEqual(coast.grade_phase(f,p)['grade'],'Unverified')
	def test_at_least_four_measured_transforms(self):
		f,p=inputs()
		for _,m in f:
			for a in m['phaseAnchors']:
				if a['key']['sectionCrossShoreMetres']==192 and a['key']['ordinal'] in ('0','-1'):a['componentSteepness']=.1
		self.assertEqual(coast.grade_phase(f,p)['grade'],'FailedMeasuredPhaseTransformation')
	def test_no_archives_cannot_pass(self):
		_,p=inputs();r=coast.grade_paths([],p);self.assertEqual(r['acceptance'],'Unverified');self.assertEqual(r['phaseTransformation']['grade'],'Unverified')
class NativeEnvelopeTests(unittest.TestCase):
	def row(self):
		return {'index':0,'correlated':True,'location':[4,6,0,127],'identity':[0,0x80000001,0,0x57415452],'positionNativeDepth':[0.,0.,0.,.5],'normalShaderDepth':[0.,1.,0.,.5],'rasterFrame':[1083179008,1087373312,12,0],'status':[0,1,0x57444e31,0]}
	def parity(self):
		raw=self.row();doc={'nativeToken':{'frameId':'12'},'records':[raw]};p={'cell':['0','0','0'],'offsetMetres':[0,0,0]};cpu={'succeeded':True,'wet':True,'position':{'cell':['0','0','0'],'offsetMetres':[0,.01,0]},'normal':[0,1,0]}
		row={'recordIndex':0,'pixel':[4,6],'identity':raw['identity'],'nativeWaterCorrelated':True,'nativeDepth':.5,'gpuNormal':[0,1,0],'queryPosition':p,'cpuSample':cpu,'meanSeaPlaneCpuSample':{'succeeded':True,'wet':False}}
		return doc,{'sampledParity':[row]}
	def test_same_root_native_parity(self):
		d,m=self.parity();r=coast.grade_sampled_parity(d,m);self.assertEqual(r['validNativeRows'],1);self.assertTrue(r['rows'][0]['withinBounds']);self.assertEqual(r['displayedDryCoverage'],'Unverified');self.assertEqual(r['sameRootDryQueries'],1)
	def test_missing_water_not_called_displayed_dry(self):
		d,m=self.parity();m['sampledParity'][0]['nativeWaterCorrelated']=False;r=coast.grade_sampled_parity(d,m);self.assertEqual(r['grade'],'Unverified');self.assertEqual(r['displayedDryCoverage'],'Unverified')
	def test_native_float_alias(self):
		d,m=self.parity();m['sampledParity'][0]['nativeDepth']=.6;self.assertEqual(coast.grade_sampled_parity(d,m)['grade'],'Unverified')
	def test_actual_camera_reach(self):
		t=topology();t.update(requestOwnerAvailable=True,camera={'cell':['0','0','0'],'offsetMetres':[.5,1,.5]},rootOrigin={'cell':['0','0','0'],'offsetMetres':[0,0,0]},finestCellMetres=1,coveredRadiusMetres=.5,requiredRadiusMetres=.4)
		r=coast.grade_stitch(t);self.assertEqual(r['reach'],'ObservedRetainedNativeReach');self.assertEqual(r['horizon'],'Unverified')
	def test_forged_covered_radius(self):
		t=topology();t.update(requestOwnerAvailable=True,camera={'cell':['0','0','0'],'offsetMetres':[.5,1,.5]},rootOrigin={'cell':['0','0','0'],'offsetMetres':[0,0,0]},finestCellMetres=1,coveredRadiusMetres=5,requiredRadiusMetres=4)
		self.assertNotIn('reach',coast.grade_stitch(t))
	def test_generated_scope_request_is_only_optional_block(self):
		_,p=inputs();r=coast.coast_measurement_request(p);self.assertEqual(set(r),{'schemaVersion','fixtureId','crestKeys'});self.assertEqual(len(r['crestKeys']),10);self.assertTrue(all(set(k)=={'band','componentIndex','ordinal','alongshoreMetres','sectionCrossShoreMetres'} for k in r['crestKeys']))
	def test_raw_bytes_cannot_be_replaced_by_json(self):
		with tempfile.TemporaryDirectory(prefix='TerraEngine-CoastScore-') as temp:
			p=pathlib.Path(temp);row=self.row();raw=struct.pack('<8I8f8I',*(row['location']+row['identity']+row['positionNativeDepth']+row['normalShaderDepth']+row['rasterFrame']+row['status']));(p/'records.bin').write_bytes(raw)
			scope={'body':{'objectId':'algorithm-only'},'runNonce':'algorithm-only','bootId':'algorithm-only','hostType':'EditorGameView','levelSha256':'0'*64};b=json.dumps(scope).encode();(p/'scope.json').write_bytes(b);stamp={'sceneGeneration':'1','epoch':'7','publicationRevision':'2','tick':'0','secondsBits':'0'};token={k:'1' for k in ('rendererGeneration','backendGeneration','viewId','targetGeneration')};token.update(frameId='12',waterEpoch='7',waterPublicationRevision='2',waterTick='0')
			doc={'schemaVersion':1,'status':'Completed','completionSerial':'1','frameId':'12','nativeToken':token,'waterStamp':stamp,'originalTarget':{'samples':1},'scope':scope,'scopeSha256':hashlib.sha256(b).hexdigest(),'raw':{'path':'records.bin','recordBytes':96,'byteCount':96,'sha256':hashlib.sha256(raw).hexdigest()},'records':[row]};path=p/'completed.json';path.write_text(json.dumps(doc));self.assertIsNone(coast.verify_archive(path)[1]);doc['records'][0]['identity'][3]=0;path.write_text(json.dumps(doc))
			with self.assertRaises(coast.EvidenceError):coast.verify_archive(path)
class DeepPhaseTests(unittest.TestCase):
	def data(self):
		p={'kind':'IsolatedDeepPhaseComparison','sourceBand':'Swell','sourceRow':0,'referenceDepthMetres':80,'sectionsCrossShoreMetres':[-100,-80],'maximumBracketSeconds':.25,'controls':[{'id':'long','angularFrequency':1.6,'ordinal':'-5','alongshoreMetres':0},{'id':'short','angularFrequency':3.2,'ordinal':'-20','alongshoreMetres':0}]};frames=[]
		for control in p['controls']:
			for section,time in ((-100,1),(-80,5 if control['id']=='long' else 9)):
				for after in (False,True):
					t=time+(.1 if after else 0);token={k:'1' for k in ('rendererGeneration','backendGeneration','viewId','targetGeneration')};token['frameId']=str(round(t*100));stamp={'sceneGeneration':'1','epoch':'1','secondsBits':str(struct.unpack('<Q',struct.pack('<d',t))[0])};a={'status':'CpuPhaseObserved','key':{'band':'Swell','componentIndex':0,'ordinal':control['ordinal'],'alongshoreMetres':0,'sectionCrossShoreMetres':section},'sectionPhaseResidualRadians':-.1 if after else .1};field={'preparedComponents':[{'band':'Swell','angularFrequency':control['angularFrequency'],'alongWaveNumber':0,'rows':[[0,80,1,0,.1,0]]}]};frames.append(({}, {'nativeToken':token,'waterStamp':stamp,'body':{'objectId':'algorithm-only'},'waveField':field,'phaseAnchors':[a]}))
		return frames,p
	def test_observed_phase_never_becomes_group(self):
		f,p=self.data();r=coast.grade_deep_phase(f,p);self.assertEqual(r['phaseSpeedComparison'],'ObservedLongerCrestPhaseTravelsFaster');self.assertEqual(r['groupDispersion'],'Unverified')
	def test_mixed_source_is_not_isolated_control(self):
		f,p=self.data()
		for _,m in f:m['waveField']['preparedComponents']*=2
		self.assertEqual(coast.grade_deep_phase(f,p)['phaseSpeedComparison'],'Unverified')
	def test_request_requires_explicit_actual_scene(self):
		_,p=self.data()
		with self.assertRaises(coast.EvidenceError):coast.coast_measurement_request(p)
		r=coast.coast_measurement_request(p,'short');self.assertEqual(len(r['crestKeys']),2);self.assertTrue(all(k['ordinal']=='-20' for k in r['crestKeys']))
class BeatEnvelopeTests(unittest.TestCase):
	def data(self):
		plan=json.loads((pathlib.Path(__file__).parents[2]/'Fixtures/Water/CoastMeasurements/packet-groups.json').read_bytes());plan['nativeSampleCount']=1;frames=[]
		for control in plan['controls']:
			cs=control['components'];ks=[c['crossWaveNumber'] for c in cs];group=(cs[1]['angularFrequency']-cs[0]['angularFrequency'])/(ks[1]-ks[0]);request=plan['envelopeRequest']
			for section in request['sectionsCrossShoreMetres']:
				for side in (-.05,.05):
					t=(section+100)/group+side;frame=round(t*100000);doc,m=NativeEnvelopeTests().parity();doc['nativeToken']={'frameId':str(frame)};doc['records'][0]['rasterFrame'][2]=frame;m.update(body={'objectId':'algorithm-only'},nativeToken={k:'1' for k in ('rendererGeneration','backendGeneration','viewId','targetGeneration')},waterStamp={'sceneGeneration':'1','epoch':'1','secondsBits':str(struct.unpack('<Q',struct.pack('<d',t))[0])});m['nativeToken']['frameId']=str(frame)
					actual=[{'band':'Swell','angularFrequency':c['angularFrequency'],'alongWaveNumber':0,'phaseRadians':c['phaseRadians'],'rows':[[0,80,c['crossWaveNumber'],0,.15,0]]} for c in cs];m['waveField']={'preparedComponents':actual}
					samples=[]
					for i in range(request['sampleCount']):
						x=request['minimumCrossShoreMetres']+i*request['spacingMetres'];phases=[c['crossWaveNumber']*x-c['angularFrequency']*t+c['phaseRadians'] for c in cs];samples.append({'crossShoreMetres':x,'heightMetres':sum(.15*math.cos(a) for a in phases),'heightGradient':[-sum(.15*c['crossWaveNumber']*math.sin(a) for c,a in zip(cs,phases)),0],'verticalVelocity':sum(.15*c['angularFrequency']*math.sin(a) for c,a in zip(cs,phases)),'depthMetres':80})
					coeff=[v for c in cs for v in (.15*math.cos(c['phaseRadians']-c['angularFrequency']*t),-.15*math.sin(c['phaseRadians']-c['angularFrequency']*t))];sections=[];dk=ks[0]-ks[1]
					for x in request['sectionsCrossShoreMetres']:
						theta=dk*(x+100)-(cs[0]['angularFrequency']-cs[1]['angularFrequency'])*t;sections.append({'crossShoreMetres':x,'amplitude':.3*abs(math.cos(theta/2)),'squaredEnvelopeGradient':-2*.15**2*dk*math.sin(theta),'squaredEnvelopeCurvature':-2*.15**2*dk*dk*math.cos(theta)})
					m['envelopeRows']=[{'status':'Observed','request':request,'samples':samples,'fit':{'coefficients':coeff,'rms':0},'sections':sections}];frames.append((doc,m))
		return frames,plan
	def test_independent_actual_sample_fit_and_travel(self):
		f,p=self.data();r=coast.grade_beat_groups(f,p);self.assertEqual(r['groupDispersion'],'ObservedLongBeatEnvelopeTravelsFaster',r)
	def test_missing_spatial_proof_cannot_be_envelope_acceptance(self):
		f,p=self.data();f[0][1]['sampledParity'][0]['nativeWaterCorrelated']=False;self.assertEqual(coast.grade_beat_groups(f,p)['groupDispersion'],'Unverified')
	def test_favorable_spatial_subset_rejected(self):
		f,p=self.data();f[0][1]['envelopeRows'][0]['samples'].pop();self.assertEqual(coast.grade_beat_groups(f,p)['groupDispersion'],'Unverified')
	def test_raw_physical_slope_cannot_be_ignored(self):
		f,p=self.data();f[0][1]['envelopeRows'][0]['samples'][0]['heightGradient'][0]+=.1;self.assertEqual(coast.grade_beat_groups(f,p)['groupDispersion'],'Unverified')
	def test_reported_fit_cannot_override_raw_combined_samples(self):
		f,p=self.data();f[0][1]['envelopeRows'][0]['fit']['coefficients'][0]+=.1;self.assertEqual(coast.grade_beat_groups(f,p)['groupDispersion'],'Unverified')
class NativeGeometryAttributeTests(unittest.TestCase):
	def geometry(self):
		bits=lambda values:list(struct.unpack('<4I',struct.pack('<4f',*values)))
		vertices=[{'currentPositionBits':bits([x,0,z,1]),'currentSurfaceBits':bits([0,0,0,1+f])} for x,z,f in ((0,0,.1),(1,0,.5),(1,1,.9),(0,1,.5))]
		t={'kind':'Ocean','rootExtentUnits':1,'finestCellMetres':1,'localGeometryOrigin':[0,0,0],'rootOrigin':{'cell':['0','0','0'],'offsetMetres':[0,0,0]},'geometryOrigin':{'cell':['0','0','0'],'offsetMetres':[0,0,0]},'maximumConservativeShoreOcclusionMetres':.0001,'vertices':vertices,'triangles':[[0,1,2,0],[0,2,3,0]],'baseTriangleCount':2,'baseVertexCount':4};doc={'scope':{'renderedGeometry':{'exclusions':[]}},'records':[{'correlated':True,'identity':[0,0x80000001,0,0x57415452],'positionNativeDepth':[.5,0,.25,.5]}]};return doc,{'topology':t}
	def test_actual_primary_footprint(self):
		d,m=self.geometry();r=coast.grade_native_footprint(d,m);self.assertEqual(r['grade'],'ObservedCompletedNativeFootprintWithinRetainedShoreGuard');self.assertEqual(r['pixelCoverage'],'Unverified')
	def test_spill_foam_is_feathered_from_uploaded_coordinates(self):
		d,m=self.geometry();t=m['topology'];t['baseTriangleCount']=0
		for vertex,(u,v) in zip(t['vertices'],((0,-1),(1,-1),(1,1),(0,1))):
			vertex['currentSurfaceBits']=list(struct.unpack('<4I',struct.pack('<4f',u,v,0,2)))
		d['records'][0]['positionNativeDepth'][:3]=[.5,0,.5]
		middle=coast.interpolated_foam(d,m,0)
		self.assertEqual(middle['interpolatedSpillCoordinates'],[.5,0]);self.assertAlmostEqual(middle['coverage'],.45)
		d['records'][0]['positionNativeDepth'][:3]=[.5,0,0]
		self.assertEqual(coast.interpolated_foam(d,m,0)['coverage'],0)
	def test_actual_missing_native_half_not_hidden_by_draws(self):
		d,m=self.geometry();m['topology']['baseTriangleCount']=1;self.assertEqual(coast.grade_native_footprint(d,m)['grade'],'Unverified')
	def test_dry_region_leak(self):
		d,m=self.geometry();d['scope']['renderedGeometry']['exclusions']=[{'waterlineOrigin':{'cell':['0','0','0'],'offsetMetres':[0,0,0]},'outer':[[.25,.25],[.75,.25],[.75,.75],[.25,.75]],'cutouts':[]}];self.assertEqual(coast.grade_native_footprint(d,m)['grade'],'Unverified')
	def test_real_primitive_attribute_not_optical_rgb(self):
		d,m=self.geometry();r=coast.interpolated_foam(d,m,0);self.assertEqual(r['grade'],'ObservedNativeInterpolatedFoamAttribute');self.assertAlmostEqual(r['coverage'],.4,places=6);self.assertEqual(r['opticalPixel'],'Unverified')
	def test_wrong_primitive_position_rejected(self):
		d,m=self.geometry();d['records'][0]['positionNativeDepth'][0]=10;self.assertEqual(coast.interpolated_foam(d,m,0)['grade'],'Unverified')
	def test_spill_never_compared_to_primary_normal(self):
		d,m=NativeEnvelopeTests().parity();m['sampledParity'][0]['nativeSurfaceKind']='SpillCrest';m['sampledParity'][0]['cpuSample']['normal']=[0,-1,0];r=coast.grade_sampled_parity(d,m);self.assertEqual(r['rows'][0]['grade'],'ObservedNativeSpillFragmentNotPrimaryParity');self.assertNotIn('withinBounds',r['rows'][0])
if __name__=='__main__':unittest.main()
