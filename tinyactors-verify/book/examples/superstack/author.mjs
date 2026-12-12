// Pump one driver request through the authenticated HTTP adapter per turn.
import { createRequire } from 'node:module'
import { readFileSync } from 'node:fs'
const load=createRequire(new URL('../../../../tinyactors-support/package.json',import.meta.url))
const {Host,compileCharts}=await import(load.resolve('@tinyactors/node'))
const name='postponing.scxml'
const charts=compileCharts([{name,text:readFileSync(new URL(name,import.meta.url),'utf8')}],{warningsAsErrors:true})

export function author(request){
  const pending=[]
  const host=new Host(charts,{system:'author',ioProcessors:{
    'urn:superstack':{receive(send){
      pending.push({tool:send.event,args:structuredClone(send.data)})
    }}
  }})
  const actor=host.spawn('postponing')
  return {
    async act(role,event,data){
      if(role!=='Alice')throw Error('Unknown driver')
      actor.send(event,data)
      await host.idle()
      if(pending.length!==1)throw Error('Expected one author request')
      const {tool,args}=pending.shift()
      const result=await request(tool,args)
      actor.send(result.decision??'scheduled',result)
      await host.idle()
      return result
    },
    close:()=>host.close()
  }
}
