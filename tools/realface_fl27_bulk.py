from concurrent.futures import ThreadPoolExecutor
import argparse
import shutil
import time
from pathlib import Path
from realface_fl27_convert import choose, prepare, HERE
from realface_league_mobile import PreparationProcess
from realface_batch import reference_hashes
from realface_batch_inventory import read, write

def lane(config, queue, group, target, refs, idx):
    worker = PreparationProcess(config['blender'], HERE/'blender_realface_budget_worker.py')
    try:
        for p in group:
            if (target/'pause').exists():
                return
            key=p['base_id']
            saved=target/'records'/f'{key}.json'
            if saved.exists():
                continue
            if shutil.disk_usage(target).free < 24*1024**3:
                raise RuntimeError('Insufficient disk space')
            started=time.monotonic()
            try:
                result=prepare(config,queue,p,refs,worker)
            except (ValueError,FileNotFoundError) as ex:
                result=dict(base_id=key,native_player_id=p['native_player_id'],status='held_input',reason=str(ex))
            write(saved,result)
            print(idx,key,result['status'],round(time.monotonic()-started,1),str(result.get('reason',''))[:100],flush=True)
    finally:
        worker.close()

def run(config,queue,ids,target,workers):
    target=target.resolve()
    target.mkdir(exist_ok=True,parents=True)
    rows={p['base_id']:p for p in choose(queue,ids)}
    refs=reference_hashes(config)
    cfg=dict(config,experimental_head_cap=5000,experimental_hair_policy='cards',
             experimental_allocations={},cache_dir=str(target/'cache'),work_dir=str(target))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures=[pool.submit(lane,cfg,queue,[rows[x] for x in ids[i::workers]],target,refs,i)for i in range(workers)]
        for done in futures:done.result()
if __name__=='__main__':
    parser=argparse.ArgumentParser()
    for k in ('config','plan','ids','work'):parser.add_argument(k,type=Path)
    parser.add_argument('--workers',type=int,choices=[1,2,3,4],default=2)
    args=parser.parse_args()
    run(read(args.config),read(args.plan),read(args.ids),args.work,args.workers)
