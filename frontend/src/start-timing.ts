import type {Snapshot} from './protocol';

export type StartTimingOutcome = 'clicked'|'request_error'|'recording'|'first_formal_fps'|'cancelled'|'failed'|'timed_out'|'interrupted';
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
  ui_click_to_first_formal_fps_ms: number|null;
}

// A UI-local monotonic duration, associated with Core by identity only. Core
// host timestamps never enter this subtraction and a previous session cannot
// satisfy the current click. Diagnostic writes do not control collection.
export class UIStartTiming {
  private pending?: {operation: string; instance: string; started: number; recordingEmitted?: boolean; sessionId?: string};
  constructor(private clock=()=>performance.now(), private context:string=crypto.randomUUID()) {}
  private event(outcome: StartTimingOutcome, session: string|null=null): StartTiming {
    const pending=this.pending!;
    const elapsed=outcome==='clicked'?0:Math.max(0,this.clock()-pending.started);
    return {schema:1,measurement:'click_handler_to_recording_commit',ui_context_id:this.context,
      core_instance_id:pending.instance,start_operation_id:pending.operation,session_id:session,
      outcome,ui_elapsed_ms:elapsed,
      ui_click_to_recording_ms:outcome==='recording'?elapsed:null,
      ui_click_to_first_formal_fps_ms:outcome==='first_formal_fps'?elapsed:null};
  }
  private hasFormalFps(snapshot: Snapshot, sessionId: string, operation: string): boolean {
    if (snapshot.lifecycle !== 'recording') return false;
    const session = snapshot.session;
    if (!session || session.id !== sessionId || session.start_operation_id !== operation) return false;
    if (typeof session.first_formal_fps_host_ns !== 'string' || !session.first_formal_fps_host_ns.length) return false;
    const fps = snapshot.metrics?.fps;
    return !!fps && fps.health === 'valid' && typeof fps.value === 'number' && Number.isFinite(fps.value) &&
      fps.late_observation !== true && fps.fresh_observation !== false;
  }
  begin(operation:string, instance:string): StartTiming[] {
    const previous=this.pending && !this.pending.recordingEmitted?[this.event('interrupted')]:[];
    this.pending={operation,instance,started:this.clock()};
    return [...previous,this.event('clicked')];
  }
  requestError(operation:string): StartTiming|undefined {
    // A host timeout does not establish whether Core accepted or started. Keep
    // observing this same operation so a late authoritative result still wins.
    if(this.pending?.operation===operation && !this.pending.recordingEmitted)return this.event('request_error');
  }
  observeAll(snapshot:Snapshot|null): StartTiming[] {
    const pending=this.pending;
    if(!pending||!snapshot)return [];
    if(snapshot.core_instance_id!==pending.instance){
      const result=pending.recordingEmitted?[]:[this.event('interrupted')];
      this.pending=undefined;return result;
    }
    const events: StartTiming[] = [];
    if(!pending.recordingEmitted){
      let outcome:StartTimingOutcome|undefined,session:string|null=null;
      if(snapshot.lifecycle==='recording'&&snapshot.session?.start_operation_id===pending.operation){
        outcome='recording';session=snapshot.session.id;
      }else if(snapshot.start_operation?.start_operation_id===pending.operation){
        const status=snapshot.start_operation.status;
        if(status==='cancelled'||status==='failed'||status==='timed_out')outcome=status;
      }
      if(!outcome)return [];
      events.push(this.event(outcome,session));
      if(outcome!=='recording'){this.pending=undefined;return events;}
      const wantsFps=Array.isArray(snapshot.session?.selected_metrics)&&snapshot.session!.selected_metrics.includes('fps');
      if(!wantsFps){this.pending=undefined;return events;}
      pending.recordingEmitted=true;
      pending.sessionId=session!;
    }
    if(pending.recordingEmitted && pending.sessionId){
      if(snapshot.lifecycle!=='recording'||snapshot.session?.id!==pending.sessionId||snapshot.session?.start_operation_id!==pending.operation){
        this.pending=undefined;return events;
      }
      if(this.hasFormalFps(snapshot,pending.sessionId,pending.operation)){
        events.push(this.event('first_formal_fps',pending.sessionId));
        this.pending=undefined;
      }
    }
    return events;
  }
  observe(snapshot:Snapshot|null): StartTiming|undefined {
    return this.observeAll(snapshot)[0];
  }
}
