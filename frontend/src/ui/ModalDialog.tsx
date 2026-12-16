import { useLayoutEffect, useRef, useState, type ReactNode, type RefObject } from 'react';
import { createPortal } from 'react-dom';
import { Icon } from './icons';

interface DialogProps {
  label: string;
  trigger?: ReactNode;
  open?: boolean;
  onOpenChange?: (open: boolean) => void;
  anchorRef?: RefObject<HTMLElement | null>;
  disabled?: boolean;
  busy?: boolean;
  className?: string;
  children: ReactNode;
  footer?: ReactNode;
  tools?: ReactNode;
  heading?: ReactNode;
  descriptionId?: string;
}

export function ModalDialog({ label, trigger, open: controlled, onOpenChange, disabled, busy,
  anchorRef, className = '', children, footer, tools, heading, descriptionId }: DialogProps) {
  const [local, setLocal] = useState(false);
  const open = controlled ?? local;
  const dialog = useRef<HTMLDialogElement>(null);
  const button = useRef<HTMLButtonElement>(null);
  const change = (next: boolean) => {
    if (busy) return;
    if (controlled === undefined) setLocal(next);
    onOpenChange?.(next);
  };

  useLayoutEffect(() => {
    const el = dialog.current;
    if (!open || !el) return;
    const previous = anchorRef?.current ?? button.current ?? document.activeElement;
    if (el.showModal) el.showModal();
    else el.setAttribute('open', '');
    (el.querySelector<HTMLElement>('[data-initial-focus]') ?? el.querySelector<HTMLButtonElement>('.icon-close'))?.focus();
    return () => {
      el.close?.();
      if (previous instanceof HTMLElement && previous.isConnected) previous.focus();
    };
  }, [open, anchorRef]);

  return <>
    {trigger != null && <button type="button" ref={button} aria-haspopup="dialog"
      aria-expanded={open} disabled={disabled} onClick={() => change(true)}>{trigger}</button>}
    {open && createPortal(
      <dialog ref={dialog} className={`aurora-dialog ${className}`} aria-label={label}
        aria-describedby={descriptionId} onCancel={e => { e.preventDefault(); change(false); }}
        onKeyDown={e => {
          if (e.key === 'Escape' && !e.nativeEvent.isComposing) {
            e.preventDefault();
            e.stopPropagation();
            change(false);
          }
        }}>
        <div className="aurora-dialog-shell top-lit-frame">
          <header className="dialog-topbar">
            <h2>{heading ?? label}</h2>
            {tools}
            <button type="button" className="icon-close" aria-label="关闭" title="关闭"
              disabled={busy} onClick={() => change(false)}><Icon name="close" size={18} /></button>
          </header>
          <hr className="hairline" />
          <div className="dialog-body">{children}</div>
          {footer && <><hr className="hairline" /><footer className="actions">{footer}</footer></>}
        </div>
      </dialog>, document.body)}
  </>;
}
