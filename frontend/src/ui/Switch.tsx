import type { ComponentProps } from 'react';

export function Switch(props: Omit<ComponentProps<'input'>, 'type'>) {
  return <input {...props} type="checkbox" className="switch" />;
}
