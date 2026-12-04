import { memo, useEffect, useMemo, useState } from 'react';
import type { Image as NativeImage } from 'react-nitro-renderer/hybrids';
import {
  Image,
  List,
  Text,
  View,
  registerView,
  useSafeAreaInsets,
  type ListRenderers,
} from 'react-nitro-renderer';
import { ShadowFeed } from 'app-shadowfeed';
import { feed, equalRow, type FeedRow, type Rows } from './feed';
import avatar from './assets/avatar.jpg';
import landscape0 from './assets/landscape0.jpg';
import landscape1 from './assets/landscape1.jpg';
import landscape2 from './assets/landscape2.jpg';

const host = new ShadowFeed();
const shadow = host.screen() === 'shadow';
// Omitting setters retains the SDK ListHost setters. Its React portals stay unchanged.
if (shadow) registerView('ListView', () => host);
// alpha.16's imported loader has one request token; sharing it between cells cancels loads.
// Decode the four bundled assets once before either list mounts, keeping scroll work identical.
let images: NativeImage[] = [];
const ready = Promise.all(
  [avatar, landscape0, landscape1, landscape2].map((asset) => asset.loadImage())
).then((loaded) => {
  images = loaded;
});
let rowRenders = 0;
host.benchmark(
  (operation, index) => {
    const item = feed.getItem(index);
    if (operation === 'single')
      feed.updateItem(index, {
        ...item,
        data: {
          ...item.data,
          title: item.data.title + ' [single]',
          text: item.data.text + '\nOne visible row updated.',
        },
      });
    else
      feed.replaceData(
        Array.from({ length: feed.itemCount }, (_, i) => {
          const old = feed.getItem(i);
          return {
            ...old,
            data: {
              ...old.data,
              title:
                old.data.title + (operation === 'refresh' ? ' [refresh]' : ''),
            },
          };
        })
      );
  },
  () => rowRenders
);
const rowLayout = { padding: 16, gap: 10, borderWidth: 0.5 };
const rowStyle = { background: 0xffffffff, borderColor: 0xe2e8e5ff };
const headerLayout = {
  flexDirection: 'row',
  alignItems: 'center',
  gap: 10,
} as const;
const avatarLayout = { width: 36, height: 36, overflow: 'hidden' } as const;
const avatarStyle = { cornerRadius: 18 };
const photoStyle = { cornerRadius: 8 };
const photoLayouts = Object.fromEntries(
  [130, 210, 300].map((height) => [
    height,
    { height, overflow: 'hidden' as const },
  ])
);
const listLayout = { flex: 1 };
const titleLayout = { paddingHorizontal: 16, paddingVertical: 12 };
const screenStyle = { background: 0xf1f5f3ff };
const Row = memo(
  function Row({ row }: { row: FeedRow }) {
    rowRenders++;
    return (
      <View layout={rowLayout} style={rowStyle}>
        <View layout={headerLayout}>
          <Image
            image={images[0]!}
            recyclingKey={row.id}
            layout={avatarLayout}
            style={avatarStyle}
          />
          <Text fontSize={16} fontWeight="semibold" color={0x193c32ff}>
            {row.title}
          </Text>
        </View>
        <Text fontSize={15} color={0x35453fff}>
          {row.text}
        </Text>
        {row.photo >= 0 && (
          <Image
            image={images[row.photo + 1]!}
            recyclingKey={row.id}
            resizeMode="cover"
            layout={photoLayouts[row.imageHeight]}
            style={photoStyle}
          />
        )}
      </View>
    );
  },
  (a, b) => equalRow(a.row, b.row)
);
const renderers: ListRenderers<Rows> = {
  text: ({ item }) => <Row row={item.data} />,
  photo: ({ item }) => <Row row={item.data} />,
};
export function App() {
  const insets = useSafeAreaInsets();
  const screenLayout = useMemo(
    () => ({ flex: 1, paddingTop: insets.top, paddingBottom: insets.bottom }),
    [insets.top, insets.bottom]
  );
  const [loaded, setLoaded] = useState(false);
  useEffect(() => {
    ready.then(() => setLoaded(true));
  }, []);
  return (
    <View layout={screenLayout} style={screenStyle}>
      <View layout={titleLayout}>
        <Text fontSize={24} fontWeight="bold" color={0x193c32ff}>
          {shadow ? 'ShadowList' : 'Nitro List'}
        </Text>
        <Text fontSize={12} color={0x51675eff}>
          2,000 seeded rows · bundled images · React Nitro
        </Text>
      </View>
      {loaded && (
        <List
          dataSource={feed}
          renderers={renderers}
          estimatedItemSize={260}
          layout={listLayout}
        />
      )}
    </View>
  );
}
