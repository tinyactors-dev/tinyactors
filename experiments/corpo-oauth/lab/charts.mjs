// The compiled image of every chart, for a tinyactors module (Node's or the
// browser's). read(path) returns a file's text, a path relative to the project
// (charts/token.scxml, protocol/policy.js): from the file system in Node,
// fetched in a browser.
export async function compileImage(tinyactors,chartNames,read) {
  const charts=await Promise.all(chartNames.map(async name=>({name,text:await read('charts/'+name)})));
  const sources=new Map(charts.map(chart=>[chart.name,chart.text]));
  const policy=await read('protocol/policy.js');
  const compiled=tinyactors.compileCharts(charts,{resolver:(base,source)=>{
    if(source==='../protocol/policy.js')return policy;
    const name=source.replace(/^\.\//,'');if(sources.has(name))return sources.get(name);
    throw Error('Unknown chart source '+source);
  }});
  const image=compiled.image;compiled.close();return image;
}
