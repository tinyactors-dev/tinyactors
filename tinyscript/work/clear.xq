(: Marks the item $id cleared: mise run work clear ID applies this to the item's file. :)
declare variable $id external;
declare variable $date external;
declare variable $commit external;
declare variable $value external;
declare variable $met external;
declare variable $reason external := '';
let $item := /audit/item[@id = $id]
return (
  delete node $item/cleared,
  insert node <cleared date="{$date}" commit="{$commit}" value="{$value}" met="{$met}">{string($reason)}</cleared> as last into $item
)
