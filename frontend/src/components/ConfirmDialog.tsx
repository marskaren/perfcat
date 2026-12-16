import { ModalDialog } from '../ui/ModalDialog';
import type { ReactNode } from 'react';

export function ConfirmDialog({
  open,
  title,
  children,
  cancelLabel = '取消',
  confirmLabel = '确认',
  confirmTone = 'danger',
  confirmDisabled = false,
  onCancel,
  onConfirm,
}: {
  open: boolean;
  title: string;
  children: ReactNode;
  cancelLabel?: string;
  confirmLabel?: string;
  confirmTone?: 'danger' | 'primary';
  confirmDisabled?: boolean;
  onCancel: () => void;
  onConfirm: () => void;
}) {
  return (
    <ModalDialog open={open} label={title} className="confirm-dialog"
      onOpenChange={onCancel} footer={<>
        <button data-initial-focus type="button" onClick={onCancel}>{cancelLabel}</button>
        <button type="button" className={confirmTone === 'danger' ? 'danger-button' : 'primary'}
          disabled={confirmDisabled} onClick={onConfirm}>{confirmLabel}</button>
      </>}>
      {children}
    </ModalDialog>
  );
}
