export type FontCharset = 1 | 2 | 3;

export type FontConverterRequest = {
  type: 'convert';
  archive: ArrayBuffer;
  fileName: string;
  charset: FontCharset;
  wasmUrl: string;
};

export type FontConverterResponse =
  | { type: 'progress'; message: string }
  | { type: 'result'; archive: ArrayBuffer; fontCount: number; family: string }
  | { type: 'error'; message: string };
