(: The board on /wip/ (data/wip.xml, a <board> of the kit's board.xsd):
   tinyscript's work packets, read from the plan in its specification at
   the newest commit of the branch it is developed on, not the commit the
   reference pins, so every build shows where the work stands.

   $spec    the specification's path;
   $commit  the commit it was read at;
   $date    that commit's date;
   $repository  the repository, for links to the commits that landed;
   $active  the packets a commit of the day before $commit names, space
            separated (site.rb, active_packets).

   A packet's status is its own when the plan says done or later, and
   otherwise read from the work: doing when a commit of that day names it,
   to do when none does, whatever the plan says, so the board never waits
   for someone to update a status. Each phase is a group, in the plan's
   order; each packet a card in its status's colour, with what is true
   now and after it, its steps, what says it is done, the packets it
   waits for, and where it landed. :)
declare default element namespace "https://www.tinyactors.dev/ns/board";
declare option output:indent "yes";

declare variable $spec external;
declare variable $commit external;
declare variable $date external;
declare variable $repository external;
declare variable $active external;

declare variable $statuses := (
  map { 'id': 'doing', 'tone': 'running', 'label': 'Doing' },
  map { 'id': 'todo', 'tone': 'waiting', 'label': 'To do' },
  map { 'id': 'done', 'tone': 'done', 'label': 'Done' },
  map { 'id': 'later', 'tone': 'stopped', 'label': 'Later' }
);

let $plan := doc($spec)/*:tinyscript/*:plan
let $unknown := distinct-values($plan//*:packet/@status[not(. = $statuses?id)])
return
  if (exists($unknown)) then error((), 'render/wip.xq: no colour for the status ' || string-join($unknown, ', '))
  else
    <board>
      <about>tinyscript's work packets at commit {substring($commit, 1, 8)} of {$date}, read from the plan in spec/tinyscript.xml; a packet is doing when a commit of the day before names it</about>
      { $statuses ! <status id="{?id}" tone="{?tone}">{?label}</status> }
      {
        for $phase in $plan/*:phase
        return
          <group id="{$phase/@id}" title="{$phase/@title}">{
            for $packet in $phase/*:packet
            return
              <card id="{$packet/@id}" status="{
                if ($packet/@status = ('done', 'later')) then string($packet/@status)
                else if ($packet/@id = tokenize($active)) then 'doing'
                else 'todo'
              }">
                <title>{normalize-space($packet/*:title)}</title>
                <field label="Now">{normalize-space($packet/*:now)}</field>
                <field label="Then">{normalize-space($packet/*:then)}</field>
                <list label="Work">{ $packet/*:work/*:step ! <item>{normalize-space(.)}</item> }</list>
                <list label="Done when">{ $packet/*:done-when/*:check ! <item>{@kind || ': ' || normalize-space(.)}</item> }</list>
                { tokenize($packet/@after) ! <ref label="After" card="{.}"/> }
                { $packet/@gates ! <field label="Gates">{string-join(tokenize(.), ', ')}</field> }
                { $packet/@decisions ! <field label="Decisions">{string-join(tokenize(.), ', ')}</field> }
                { $packet/@landed ! <link label="Landed" href="{$repository}/commit/{.}">{substring(., 1, 8)}</link> }
              </card>
          }</group>
      }
    </board>
