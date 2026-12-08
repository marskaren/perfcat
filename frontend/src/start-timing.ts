import type {Snapshot} from './protocol';

export type StartTimingOutcome = 'clicked'|'request_error'|'recording'|'cancelled'|'failed'|'timed_out'|'interrupted';
export interface StartTiming {
  schema: 1;
  measurement: 'click_handler_to_recording_commit';
  ui_context_id: string;
  core_instance_id: string;
  start_operation_id: string;
  session_id: string|null;
  outcome: StartTimingOutcome;
  ui_elapsed_ms: number;
  ui_click_to_recording_ms: number|null;
}

// A UI-local monotonic duration, associated with Core by identity only. Core
// host timestamps never enter this subtraction and a previous session cannot
// satisfy the current click. Diagnostic writes do not control collection.
export class UIStartTiming {
  private pending?: {operation: string; instance: string; started: number};
  constructor(private clock=()=>performance.now(), private context:string=crypto.randomUUID()) {}
  private event(outcome: StartTimingOutcome, session: string|null=null): StartTiming {
    const pending=this.pending!;
    const elapsed=outcome==='clicked'?0:Math.max(0,this.clock()-pending.started);
    return {schema:1,measurement:'click_handler_to_recording_commit',ui_context_id:this.context,
      core_instance_id:pending.instance,start_operation_id:pending.operation,session_id:session,
      outcome,ui_elapsed_ms:elapsed,ui_click_to_recording_ms:outcome==='recording'?elapsed:null};
  }
  begin(operation:string, instance:string): StartTiming[] {
    const previous=this.pending?[this.event('interrupted')]:[];
    this.pending={operation,instance,started:this.clock()};
    return [...previous,this.event('clicked')];
  }
  requestError(operation:string): StartTiming|undefined {
    // A host timeout does not establish whether Core accepted or started. Keep
    // observing this same operation so a late authoritative result still wins.
    if(this.pending?.operation===operation)return this.event('request_error');
  }
  observe(snapshot:Snapshot|null): StartTiming|undefined {
    const pending=this.pending;
    if(!pending||!snapshot)return;
    let outcome:StartTimingOutcome|undefined,session:string|null=null;
    if(snapshot.core_instance_id!==pending.instance)outcome='interrupted';
    else if(snapshot.lifecycle==='recording'&&snapshot.session?.start_operation_id===pending.operation){
      outcome='recording';session=snapshot.session.id;
    }else if(snapshot.start_operation?.start_operation_id===pending.operation){
      const status=snapshot.start_operation.status;
      if(status==='cancelled'||status==='failed'||status==='timed_out')outcome=status;
    }
    if(!outcome)return;
    const result=this.event(outcome,session);this.pending=undefined;return result;
  }
}
