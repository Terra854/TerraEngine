"""Materialize a separate genuine narrowband beat-group project, launch nothing.
python Tests/Tools/Water/WaterCoastPacketProject.py --install-root <Testing/Build>
		--output <fresh-directory> --control long|short
Original fixtures are hash-checked and never modified. Managed compilation and
native execution remain explicit parent steps using the bundled installed SDK.
"""
import argparse,copy,hashlib,json,math,pathlib,shutil,uuid

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def write(p,data):p.parent.mkdir(parents=True,exist_ok=True);p.write_text(json.dumps(data,indent=2)+'\n')
def build(install,output,control,recipe=None,fixture=None):
	repo=pathlib.Path(__file__).resolve().parents[3];install=pathlib.Path(install).resolve();out=pathlib.Path(output).resolve();fixture=pathlib.Path(fixture).resolve() if fixture else repo/'Tests/Fixtures/Water/CoastWaveScenes';recipe=pathlib.Path(recipe).resolve() if recipe else repo/('Tests/Fixtures/Water/CoastMeasurements/fixed-sections.json' if control=='shore' else 'Tests/Fixtures/Water/CoastMeasurements/packet-groups.json')
	if out.exists():raise ValueError('Output must be fresh; no prior evidence is replaced')
	for source in (install,fixture):
		if out==source or source in out.parents or out in source.parents:raise ValueError('Source/install/output must be disjoint')
	for p in [install,fixture,*fixture.rglob('*')]:
		if p.is_symlink() or p.is_junction():raise ValueError('Fixture/install cannot use reparse inputs')
	plan=json.loads(recipe.read_bytes());selected=[{'id':'shore','sourceScenario':plan['sourceScenario']}] if control=='shore' else [c for c in plan['controls'] if c['id']==control]
	if len(selected)!=1:raise ValueError('Explicit actual group control required')
	selected=selected[0];inventory=json.loads((fixture/'source-files.json').read_bytes())
	for e in inventory['files']:
		p=fixture/e['path']
		if sha(p)!=e['sha256'] or p.stat().st_size!=e['bytes']:raise ValueError('Original fixture bytes changed: '+e['path'])
	sceneSource=fixture/('project/Assets/Scenes/CoastWave-'+selected['sourceScenario']+'.tescene');scene=json.loads(sceneSource.read_bytes());body=[o for o in scene['objects'] if 'WaterBodyComponent' in o.get('components',{})]
	if len(body)!=1:raise ValueError('Need exactly one original real Water body')
	water=body[0]['components']['WaterBodyComponent'];original=copy.deepcopy(water)
	if water['preset']!=3:raise ValueError('Expected original Ocean control')
	if control!='shore':
		if water['boundary']['bottomDepthMetres']!=80 or water['shoreDepthAsset'] is not None:raise ValueError('Expected original uniform-depth Ocean control')
		waves=water['waves'];waves['still']=False;waves['swellEnabled']=True;waves['windEnabled']=False;waves['meanCurrentEnabled']=False;waves['swell']=[{'amplitudeMetres':c['amplitudeMetres'],'angularFrequency':c['angularFrequency'],'direction':[1,0],'phaseRadians':c['phaseRadians']} for c in selected['components']];waves['wind']=[]
	cameraChange=None
	if control=='shore':
		cameras=[o for o in scene['objects'] if 'CameraComponent' in o.get('components',{})]
		if len(cameras)!=1:raise ValueError('Expected one real authored camera')
		position=[-110,40,65];target=[-54,0,0];f=[b-a for a,b in zip(position,target)];length=math.sqrt(sum(x*x for x in f));f=[x/length for x in f];right=[-f[2],0,f[0]];length=math.sqrt(sum(x*x for x in right));right=[x/length for x in right];up=[right[1]*f[2]-right[2]*f[1],right[2]*f[0]-right[0]*f[2],right[0]*f[1]-right[1]*f[0]];m=[[right[i],up[i],-f[i]] for i in range(3)];trace=sum(m[i][i] for i in range(3));w=math.sqrt(1+trace)/2;q=[w,(m[2][1]-m[1][2])/(4*w),(m[0][2]-m[2][0])/(4*w),(m[1][0]-m[0][1])/(4*w)];transform=cameras[0]['components']['Transform'];transform['WorldPose']['position']['offsetMetres']=position;transform['WorldPose']['rotation']=q;transform['ParentRelativePose']['translationMetres']=position;transform['ParentRelativePose']['rotation']=q;cameras[0]['components']['CameraComponent']['verticalFovDegrees']=70;cameraChange={'position':position,'lookAt':target,'fovDegrees':70,'purpose':'One real wide authored camera observes both fixed physical sections; camera indices never label crests'}
	project=out/'project';shutil.copytree(fixture/'project',project)
	refs=project/'Build/Assembly-CSharp/References';scripts=project/'Assets/Scripts';refs.mkdir(parents=True);scripts.mkdir(parents=True,exist_ok=True)
	for source,target in [(install/'Tests/Fixtures/PostProcessing/Assembly-CSharp.csproj',project/'Assembly-CSharp.csproj'),(install/'Editor/Managed/TerraEngine.CSharp.dll',refs/'TerraEngine.CSharp.dll'),(install/'Editor/Managed/Analyzers/TerraEngine.Export.Generator.dll',refs/'TerraEngine.Export.Generator.dll'),(install/'Tests/Fixtures/Water/EarlyRendererProbe/WaterRendererProbeScript.cs',scripts/'WaterRendererProbeScript.cs'),(repo/'Tests/Fixtures/Water/CoastMeasurements/WaterCoastClockFixture.cs',scripts/'WaterCoastClockFixture.cs')]:shutil.copyfile(source,target)
	template=json.loads((install/'Tests/Tools/Correctness/Fixtures/ManagedExportProject/Assets/Scenes/Startup.tescene').read_bytes());controller=copy.deepcopy(template['objects'][1]);controller['uuid']='e5390000000000000000000000000001';controller['name']='RealCoastClockController';binding=json.loads(controller['components']['Script']['BindingsJson'])
	if len(binding)!=1:raise ValueError('Known genuine Script binding template changed')
	binding[0]['className']='WaterCoastClockFixture';binding[0]['bindingId']='e5390000000000000000000000000002';controller['components']['Script']['BindingsJson']=json.dumps(binding,separators=(',',':'));scene['objects'].append(controller);scene['name']='Coast beat group '+control
	relative='Assets/Scenes/CoastPacket-'+control+'.tescene';write(project/relative,scene);game=json.loads((project/'game.json').read_bytes());game['gameId']='water-beat-group-'+uuid.uuid4().hex;game['name']='Measured Coast beat '+control;game['startupScene']=relative.removeprefix('Assets/');write(project/'game.json',game)
	profile=json.loads((fixture/('project/BuildProfiles/CoastWave-'+selected['sourceScenario']+'.json')).read_bytes());profile.update(id='CoastPacket-'+control,name='CoastPacket-'+control,startupScene=game['startupScene'],enableManagedCompilation=True,enableVulkanValidationLayers=True);write(project/('BuildProfiles/CoastPacket-'+control+'.json'),profile)
	# Frozen physical sample rays are chosen without reading candidate images.
	points=plan.get('nativePoints',[[x,0,z] for x in (-100,-8) for z in (-8,-4,0,4,8)]) if control=='shore' else [[x,0,z] for z in (-2,0,2) for x in (-100,-90,-80,-70,-60)]
	if not isinstance(points,list) or not 1<=len(points)<=64 or any(not isinstance(point,list) or len(point)!=3 or any(not isinstance(v,(int,float)) or isinstance(v,bool) or not math.isfinite(v) for v in point) for point in points):raise ValueError('Predeclared finite native physical point recipe required')
	write(out/'native-points.json',{'schemaVersion':1,'fixtureId':'coast-beat-fixed-spatial-rays-v1','points':points,'selection':'Predeclared physical mean-sea positions; all must project with2pixel erosion, no image-based filtering'})
	result={'schemaVersion':1,'fixtureId':'water-coast-measurement-project-v1','status':'PreparedOnly','acceptance':'Unverified','control':control,'project':str(project),'scene':relative,'sceneSha256':sha(project/relative),'sourceScene':str(sceneSource),'sourceSceneSha256':sha(sceneSource),'recipe':str(recipe),'recipeSha256':sha(recipe),'originalWaterComponent':original,'actualAuthoredWaterComponent':water,'clockFixtureSha256':sha(scripts/'WaterCoastClockFixture.cs'),'pointsSha256':sha(out/'native-points.json'),'durationSeconds':plan.get('maximumObservationSeconds',plan.get('collection',{}).get('maximumObservationSeconds')),'cameraChange':cameraChange,'installRoot':str(install),'runNonce':uuid.uuid4().hex,'bootId':uuid.uuid4().hex,'nativeSource':'Ordinary authored Game camera; no dedicated camera, substitute rendering or manufactured observation'};write(out/'coast-project.json',result);return result
if __name__=='__main__':
	p=argparse.ArgumentParser(description=__doc__);p.add_argument('--install-root',required=True);p.add_argument('--output',required=True);p.add_argument('--control',choices=['long','short','shore'],required=True);p.add_argument('--recipe');a=p.parse_args();r=build(a.install_root,a.output,a.control,recipe=a.recipe);print(json.dumps(r,indent=2))
