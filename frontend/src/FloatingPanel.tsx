import { Icon } from './ui/icons';
import { useEffect, useId, useRef, useState } from 'react';
import type { ReactNode, RefObject } from 'react';
import { createPortal } from 'react-dom';

// Native popovers live above scroll containers and light-dismiss one another.
export function FloatingPanel({
  label,
  trigger,
  triggerTitle,
  children,
  className = '',
  triggerClassName = '',
  open: controlledOpen,
  onOpenChange,
  disabled = false,
  anchorRef,
}: {
  label: string;
  trigger?: ReactNode;
  triggerTitle?: string;
  children: ReactNode;
  className?: string;
  triggerClassName?: string;
  open?: boolean;
  onOpenChange?: (open: boolean) => void;
  disabled?: boolean;
  anchorRef?: RefObject<HTMLElement | null>;
}) {
  const button = useRef<HTMLButtonElement>(null);
  const panel = useRef<HTMLDivElement>(null);
  const id = useId();
  const [internalOpen, setInternalOpen] = useState(false);
  const isControlled = controlledOpen !== undefined;
  const open = isControlled ? controlledOpen : internalOpen;

  const getAnchor = () => anchorRef?.current ?? button.current;

  const setOpenState = (next: boolean) => {
    if (!isControlled) setInternalOpen(next);
    onOpenChange?.(next);
  };

  useEffect(() => {
    const popup = panel.current;
    if (!popup || !isControlled) return;
    const nativeSupported = typeof popup.showPopover === 'function';
    if (nativeSupported) {
      const currentlyOpen = popup.matches(':popover-open');
      try {
        if (controlledOpen && !currentlyOpen) popup.showPopover();
        else if (!controlledOpen && currentlyOpen) popup.hidePopover();
      } catch {
        /* ignore detached popover transitions */
      }
    }
  }, [controlledOpen, isControlled]);

  useEffect(() => {
    if (!open) return;
    const place = () => {
      const popup = panel.current;
      if (!popup) return;
      if (typeof popup.showPopover === 'function' && !popup.matches(':popover-open')) return;
      const margin = 12;
      const gap = 8;
      const anchor = getAnchor();
      if (!anchor) {
        popup.style.maxHeight = `${Math.max(160, Math.min(520, innerHeight - margin * 2))}px`;
        const bounds = popup.getBoundingClientRect();
        popup.style.left = `${Math.max(margin, innerWidth - bounds.width - margin)}px`;
        popup.style.top = `${Math.max(margin, Math.min(64, innerHeight - bounds.height - margin))}px`;
        return;
      }
      const rect = anchor.getBoundingClientRect();
      if (rect.width === 0 && rect.height === 0) {
        popup.style.maxHeight = `${Math.max(160, Math.min(520, innerHeight - margin * 2))}px`;
        const bounds = popup.getBoundingClientRect();
        popup.style.left = `${Math.max(margin, innerWidth - bounds.width - margin)}px`;
        popup.style.top = `${Math.max(margin, Math.min(64, innerHeight - bounds.height - margin))}px`;
        return;
      }
      if (rect.bottom < 0 || rect.top > innerHeight) {
        if (typeof popup.hidePopover === 'function') popup.hidePopover();
        else setOpenState(false);
        return;
      }
      const below = innerHeight - rect.bottom - gap - margin;
      const above = rect.top - gap - margin;
      const useBelow = below >= Math.min(popup.scrollHeight, 300) || below >= above;
      popup.style.maxHeight = `${Math.max(100, Math.min(520, useBelow ? below : above))}px`;
      const bounds = popup.getBoundingClientRect();
      popup.style.left = `${Math.max(margin, Math.min(rect.left, innerWidth - bounds.width - margin))}px`;
      popup.style.top = `${Math.max(margin, Math.min(useBelow ? rect.bottom + gap : rect.top - gap - bounds.height, innerHeight - bounds.height - margin))}px`;
    };
    place();
    window.addEventListener('resize', place);
    window.addEventListener('scroll', place, true);
    const observer = typeof ResizeObserver !== 'undefined' ? new ResizeObserver(place) : null;
    if (observer && panel.current) observer.observe(panel.current);
    const anchor = getAnchor();
    if (observer && anchor?.parentElement) observer.observe(anchor.parentElement);
    return () => {
      observer?.disconnect();
      window.removeEventListener('resize', place);
      window.removeEventListener('scroll', place, true);
    };
  }, [open]);

  const closePopup = () => {
    const popup = panel.current;
    if (popup && typeof popup.hidePopover === 'function') {
      try {
        if (popup.matches(':popover-open')) popup.hidePopover();
      } catch {
        /* ignore */
      }
    }
    setOpenState(false);
    getAnchor()?.focus();
  };

  useEffect(() => {
    if (!open) return;
    if (typeof HTMLElement !== 'undefined' && typeof HTMLElement.prototype.showPopover === 'function') {
      return;
    }
    // jsdom fallback for Escape and click-outside light-dismiss
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.key === 'Escape') {
        e.stopPropagation();
        closePopup();
      }
    };
    const onPointerDown = (e: MouseEvent) => {
      const target = e.target as Node | null;
      if (!target) return;
      if (panel.current?.contains(target)) return;
      if (getAnchor()?.contains(target)) return;
      closePopup();
    };
    window.addEventListener('keydown', onKeyDown);
    document.addEventListener('mousedown', onPointerDown);
    return () => {
      window.removeEventListener('keydown', onKeyDown);
      document.removeEventListener('mousedown', onPointerDown);
    };
  }, [open]);

  const handleTriggerClick = () => {
    const popup = panel.current;
    if (!popup || typeof popup.showPopover !== 'function') {
      setOpenState(!open);
      return;
    }
    if (isControlled) {
      setOpenState(!open);
    }
  };

  const useNativeTriggerAttrs = !isControlled;

  return (
    <>
      {trigger !== undefined && (
        <button
          ref={button}
          type="button"
          disabled={disabled}
          popoverTarget={useNativeTriggerAttrs ? id : undefined}
          popoverTargetAction={useNativeTriggerAttrs ? 'toggle' : undefined}
          className={`floating-panel-trigger ${triggerClassName}`.trim()}
          aria-haspopup="dialog"
          title={triggerTitle}
          aria-label={typeof trigger === 'string' ? trigger : undefined}
          aria-expanded={open}
          onClick={handleTriggerClick}
        >
          {trigger}{!triggerClassName.includes('no-chevron') && <Icon name="chevron" />}
        </button>
      )}
      {createPortal(
        <div
          id={id}
          ref={panel}
          popover="auto"
          role="dialog"
          aria-label={label}
          className={`floating-panel top-lit-frame ${className}`.trim()}
          style={
            typeof HTMLElement !== 'undefined' &&
            typeof HTMLElement.prototype.showPopover !== 'function'
              ? { display: open ? 'block' : 'none' }
              : undefined
          }
          onKeyDown={e => {
            if (e.key === 'Escape') {
              e.stopPropagation();
              closePopup();
            }
          }}
          onToggle={e => {
            const next = e.currentTarget.matches(':popover-open');
            setOpenState(next);
            if (!next) getAnchor()?.focus();
          }}
        >
          <header>
            <b>{label}</b>
            <button
              type="button"
              className="icon-close" aria-label="关闭" title="关闭"
              onClick={closePopup}
            >
              <Icon name="close" size={18} />
            </button>
          </header>
          <div className="floating-panel-body">{(!isControlled || open) ? children : null}</div>
        </div>,
        document.body,
      )}
    </>
  );
}
