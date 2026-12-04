import { iOS } from 'nitro-core';
import type { View } from 'react-nitro-renderer/hybrids';
import type { EdgeInsets } from 'react-nitro-renderer';
export * from '#nitro/ShadowFeed';

export interface FeedItem {
  id: string;
  type: string;
  version: number;
  width?: number;
  height?: number;
}
@iOS({ language: 'swift', implementation: { className: 'HybridShadowFeed' } })
export declare class ShadowFeed extends View {
  public constructor();
  screen(): string;
  benchmark(
    command: (operation: string, index: number) => void,
    renders: () => number
  ): void;
  setHorizontal(horizontal: boolean): void;
  setEstimatedItemSize(size: number | undefined): void;
  setContentPadding(padding: EdgeInsets): void;
  showsVerticalScrollIndicator: boolean;
  showsHorizontalScrollIndicator: boolean;
  applySnapshot(
    items: FeedItem[],
    animated: boolean,
    renderer: (
      cellId: number,
      container: View,
      itemId: string,
      index: number
    ) => void,
    onApplied: () => void
  ): void;
  clearDataSource(): void;
}
