import {existsSync} from 'node:fs';import {fileURLToPath} from 'node:url';
export function sxmlPath(){return process.env.SXML_BIN || [new URL('.tools/sxml',import.meta.url),new URL('../tools/sxml-0.2.0-x86_64-linux/sxml',import.meta.url)].map(fileURLToPath).find(existsSync)||'sxml'}
