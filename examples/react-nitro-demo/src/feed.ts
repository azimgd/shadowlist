import { createListDataSource, type ListItem } from 'react-nitro-renderer';
export type FeedRow = {
  id: string;
  title: string;
  text: string;
  photo: number;
  imageHeight: number;
};
export type Rows = { text: FeedRow; photo: FeedRow };
let seed = 0x51ad01;
const random = () =>
  (seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0) / 4294967296;
const phrases = [
  'Morning light on the trail.',
  'A quiet moment by the water.',
  'Notes from another small adventure.',
  'Taking the longer way home.',
];
export const rows = Array.from({ length: 2000 }, (_, index) => {
  const lines = 1 + Math.floor(random() * 12);
  const photo = random() < 1 / 3 ? Math.floor(random() * 3) : -1;
  return {
    id: `feed-${index}`,
    title: `Field note ${index + 1} / 2000`,
    text: Array.from(
      { length: lines },
      () => phrases[Math.floor(random() * phrases.length)]
    ).join('\n'),
    photo,
    imageHeight: [130, 210, 300][Math.floor(random() * 3)]!,
  };
});
export const equalRow = (a: FeedRow, b: FeedRow) =>
  a.id === b.id &&
  a.title === b.title &&
  a.text === b.text &&
  a.photo === b.photo &&
  a.imageHeight === b.imageHeight;
const equalItem = (a: ListItem<Rows>, b: ListItem<Rows>) =>
  equalRow(a.data, b.data);
export const feed = createListDataSource<Rows>({
  isContentEqualByType: { text: equalItem, photo: equalItem },
});
feed.replaceData(
  rows.map((data) => ({
    type: data.photo < 0 ? 'text' : 'photo',
    key: data.id,
    data,
  }))
);
