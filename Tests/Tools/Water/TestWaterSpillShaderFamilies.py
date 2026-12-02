"""Compile real Water spill families offline with bundled DXC.
Run from repo root: python Tests/Tools/Water/TestWaterSpillShaderFamilies.py
Optional --spirv-val PATH validates every module using a developer validation tool.
This creates only ignored supporting evidence and does not install or launch a GPU.
"""
import argparse,json,pathlib,subprocess
p=argparse.ArgumentParser();p.add_argument('--output',default='out/validation/water/sol-1-ocean-spill-qualification');p.add_argument('--spirv-val');a=p.parse_args()
r=pathlib.Path.cwd();out=(r/a.output).resolve();out.mkdir(parents=True,exist_ok=True)
dxc=r/'External/dxc/windows/bin/x64/dxc.exe';src=r/'Engine/Shaders/Water';records=[]
rows=[('base-mesh','WaterSurface.mesh.hlsl','ms_6_5',[]),('base-optics','WaterSurfaceOptics.frag.hlsl','ps_6_0',[]),('spill-mesh','WaterSurfaceSpill.mesh.hlsl','ms_6_5',[]),('finite-spill','WaterSurfaceSpillOptics.frag.hlsl','ps_6_0',[]),('ocean-spill','WaterSurfaceSpillOptics.frag.hlsl','ps_6_0',['TERRAENGINE_WATER_OCEAN_SHAPES=1','TERRAENGINE_WATER_OCEAN_RECTANGLES=0']),('rectangle-spill','WaterSurfaceSpillOptics.frag.hlsl','ps_6_0',['TERRAENGINE_WATER_OCEAN_SHAPES=1','TERRAENGINE_WATER_OCEAN_RECTANGLES=1'])]
for name,camera,zero in [('motion-total',0,0),('motion-camera',1,0),('motion-total-sample-zero',0,1),('motion-camera-sample-zero',1,1)]:rows.append((name,'WaterSurfaceSpillMotion.frag.hlsl','ps_6_0',[f'WATER_CAMERA_ONLY={camera}',f'WATER_SAMPLE_ZERO={zero}']))
for name,file,profile,defines in rows:
 cmd=[str(dxc),'-T',profile,'-E','main','-spirv','-fspv-target-env=vulkan1.3','-WX','-I',str(r/'Engine/Shaders/PostProcess')]
 for define in defines:cmd+=['-D',define]
 cmd+=['-Fo',str(out/(name+'.spv')),str(src/file)]
 result=subprocess.run(cmd,capture_output=True,text=True);records.append({'name':name,'command':cmd,'exitCode':result.returncode,'output':result.stdout+result.stderr})
 if result.returncode:raise RuntimeError(records[-1])
 if a.spirv_val:
  cmd=[a.spirv_val,'--target-env','vulkan1.3',str(out/(name+'.spv'))];result=subprocess.run(cmd,capture_output=True,text=True);records[-1]['validator']={'command':cmd,'exitCode':result.returncode,'output':result.stdout+result.stderr}
  if result.returncode:raise RuntimeError(records[-1])
(out/'shader-checks.json').write_text(json.dumps({'gpuExecution':False,'records':records},indent=2));print(f'{len(rows)} real shader compilations passed'+('; SPIR-V validation passed' if a.spirv_val else '; SPIR-V validation not requested'))

