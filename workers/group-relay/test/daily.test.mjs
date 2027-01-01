// The day's course:  node test/daily.test.mjs
import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { dailyCourse } from "../worker.js";

const folder = new URL("../../../resources/courses/", import.meta.url);
const bundled = readdirSync(folder).map((file) => JSON.parse(readFileSync(new URL(file, folder))).id);

for (const sport of ["cycling", "rowing"]) {
  const days = Array.from({ length: 2000 }, (_, day) => dailyCourse(sport, 20000 + day));
  const used = new Set(days);
  for (const course of used) assert.ok(bundled.includes(course), `${course} is not in the app`);
  // Every course once before any comes back.
  for (let day = 0; day + used.size <= days.length; ++day) assert.equal(new Set(days.slice(day, day + used.size)).size, used.size);
  console.log(sport, used.size, "courses;", days.slice(0, 9).join(", "));
}
assert.equal(new Set([...Array(2000).keys()].map((day) => dailyCourse("cycling", day))).size
             + new Set([dailyCourse("rowing", 1)]).size, bundled.length, "a course of the app is missing from the rooms");
console.log("daily course test passed");
