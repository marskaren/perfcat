import { useRef, type ComponentProps } from 'react';
import { Icon } from './icons';

export function SearchField({ value, onValue, ...props }: Omit<ComponentProps<'input'>, 'type' | 'onChange'> & {
  value: string; onValue: (value: string) => void;
}) {
  const input = useRef<HTMLInputElement>(null);
  return <span className="search-field">
    <Icon name="search" />
    <input {...props} type="search" ref={input} value={value} onChange={e => onValue(e.target.value)} />
    {value && <button type="button" aria-label="清空搜索" onClick={() => {
      onValue('');
      input.current?.focus();
    }}><Icon name="close" /></button>}
  </span>;
}
