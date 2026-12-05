"""Real Core command/job fit with fixed synthetic SD-0 data and six workers."""
import json
import os
import hashlib
from pathlib import Path
import numpy as np
import sst_jfm as api
import jsonmeas_native as native
from bench import measure, record

n = 256
m = int(os.environ.get('JSONMEAS_CASE', '0'))
v = np.linspace(.05, .6, n)
current = 1e-10*np.expm1(v/(1.3*8.617333262145e-5*300))
request = dict(voltage_V=v.tolist(), current_A=current.tolist(), temperature_K=300.,
               model_id='SD-0', objective_mode='signed_sigma', sigma_abs_A=1e-12,
               noise_percent=1., start_perturbation_percent=5., max_iterations=2500,
               backend='cpu', seed=42, samples=m,
               parameters=dict(I0_A=1.1e-10, ideality_factor=1.35))
fit_request={**request,'samples':0}
base_fit=api.fit(fit_request)
assert base_fit['ok'] and base_fit['accepted'] and base_fit['converged'],base_fit
fit_dom={**fit_request,'method':'lm','parameters':{'I0':1.1e-10,'A':1.35}}
fit_text=json.dumps(fit_dom,allow_nan=False)
if m:request['parameters']=base_fit['parameters']
dom = {**request, 'method':'lm', 'parameters':{'I0':request['parameters']['I0_A'], 'A':request['parameters']['ideality_factor']}}
text = json.dumps(dom, allow_nan=False)
def public():
    if m:
        fitted=api.fit(fit_request)
        return api.fit({**request,'parameters':fitted['parameters']})
    return api.fit(request)
captured_inputs=[];captured_outputs=[]
original_dumps,original_loads=json.dumps,json.loads
def capture_input(value,*args,**kwargs):
    text=original_dumps(value,*args,**kwargs);captured_inputs.append(text);return text
def capture_output(value,*args,**kwargs):
    captured_outputs.append(value);return original_loads(value,*args,**kwargs)
json.dumps,json.loads=capture_input,capture_output
try:reference=public()
finally:json.dumps,json.loads=original_dumps,original_loads
assert len(captured_inputs)==len(captured_outputs)==(2 if m else 1)
assert reference['ok'], reference
if m:
    assert len(reference['samples']) == m
    assert reference['accepted_count'] > 0 and reference['converged_count'] > 0
    reference_science = [(s['parameters'],s['iterations'],s['converged'],s['accepted'],s['chi_squared']) for s in reference['samples']]
else:
    assert reference['accepted'] and reference['converged'], reference
    reference_science = (reference['parameters'], reference['iterations'],reference['chi_squared'])
(Path(os.environ['JSONMEAS_OUT'])/f'jfm-M{m}.science.json').write_text(json.dumps(dict(
    points=n,samples=m,base_parameters=base_fit['parameters'],base_iterations=base_fit['iterations'],base_chi_squared=base_fit['chi_squared'],input_sha256=hashlib.sha256(v.tobytes()+current.tobytes()).hexdigest(),
    accepted=reference.get('accepted_count',reference.get('accepted')),
    converged=reference.get('converged_count',reference.get('converged')),
    iterations=sum(s['iterations'] for s in reference['samples']) if m else reference['iterations'],
    chi_squared=[s['chi_squared'] for s in reference['samples']] if m else reference['chi_squared'],
    science_sha256=hashlib.sha256(json.dumps(reference_science,sort_keys=True).encode()).hexdigest())),encoding='utf-8')

kernel_times=[]
def check(name, result):
    if name.endswith('public'):
        assert result['ok'], result
        science = ([(s['parameters'],s['iterations'],s['converged'],s['accepted'],s['chi_squared']) for s in result['samples']]
                   if m else (result['parameters'],result['iterations'],result['chi_squared']))
        assert science == reference_science
        if m:kernel_times.append(result['total_ms'])
    else:
        parsed = json.loads(result[0])
        assert parsed['ok'], parsed
        if m:
            assert parsed['samples']==reference['samples']
            assert parsed['noisy_current_A']==reference['noisy_current_A']
            base=json.loads(result[4])
            assert base['parameters']=={'I0':base_fit['parameters']['I0_A'],'A':base_fit['parameters']['ideality_factor']}
            assert base['iterations']==base_fit['iterations']
        else:
            parameters={dict(I0='I0_A',A='ideality_factor')[k]:v for k,v in parsed['parameters'].items()}
            assert (parameters,parsed['iterations'],parsed['chi_squared'])==reference_science

stages=[]
def staged():
    initial=native.fit_stages(fit_text) if m else None
    value = native.fit_stages(text)
    if m:value=(value[0],*(initial[i]+value[i] for i in range(1,4)),initial[0])
    stages.append(value[1:4])
    return value
prefix = f'jfm.M{m}'
measure({prefix+'.public': public, prefix+'.native_stages': staged},
        repeats=5, check=check, points=n, samples=m, seed=42, workers=6,
        accepted=reference.get('accepted_count',int(reference.get('accepted',False))),
        converged=reference.get('converged_count',int(reference.get('converged',False))),
        iterations=(sum(s['iterations'] for s in reference['samples']) if m else reference['iterations']),
        input_bytes=sum(len(s.encode()) for s in captured_inputs), output_bytes=sum(len(s.encode()) for s in captured_outputs))
for index, label in enumerate(('cpp_input_parse','job_and_result_dom','cpp_output_dump')):
    record(prefix+'.'+label,[s[index] for s in stages[1:]], points=n,samples=m)
if m:record(prefix+'.solver',[*kernel_times[1:]],points=n,samples=m)
out = captured_outputs[-1]
measure({prefix+'.tolist':lambda:(v.tolist(),current.tolist()),
         prefix+'.py_encode':lambda:json.dumps(request), prefix+'.py_decode':lambda:json.loads(out)},
        points=n,samples=m,input_bytes=len(text.encode()),output_bytes=len(out.encode()))
measure({prefix+'.cpp_parse':lambda:native.parse(captured_inputs[-1]), prefix+'.cpp_dump':native.reencode},
        points=n,samples=m,input_bytes=len(text.encode()),output_bytes=len(out.encode()))
if m:
    native.noisy_setup(json.dumps(reference))
    noisy_stages=[]
    def noisy():
        value=native.noisy_stages();noisy_stages.append(value[1:]);return value
    def noise_check(name, result):
        if name.endswith('noisy_array'):
            np.testing.assert_array_equal(result,reference['noisy_current_A'])
        else:
            assert json.loads(result[0]) == reference['noisy_current_A']
    measure({prefix+'.noisy_build_dump':noisy,prefix+'.noisy_array':native.noisy_array},check=noise_check,points=n,samples=m,numeric_bytes=8*m*n)
    for index,label in enumerate(('noisy_build_dom','noisy_dump')):
        record(prefix+'.'+label,[s[index] for s in noisy_stages[1:]],points=n,samples=m,
               numeric_bytes=8*m*n,output_bytes=len(native.noisy_stages()[0].encode()))
